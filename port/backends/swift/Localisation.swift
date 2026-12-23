import Foundation
import CoreFoundation
import CZpfm

/// The language as the core loads it (zpf_language_load) and its catalogue
/// (zpf_catalogue_open), which never changes once read: reads may come from
/// engine workers. Loading happens at startup (or explicitly in isolated
/// tests), never on Apply.
public final class NativeLocalisation: @unchecked Sendable {
    public static let shared = NativeLocalisation()
    private let lock = NSLock()
    private var catalogue: OpaquePointer?
    private var language = "en"
    private var loaded = NativeLocalisation.emptyLoad()
    /// The folder of the last load when it could not be listed.
    private var unlisted: CatalogueFolder?
    /// The catalogue that actually loaded, including fallback; never the request.
    public var loadedLanguage: String {
        lock.lock()
        defer { lock.unlock() }
        return language
    }
    public var isRightToLeft: Bool {
        CFLocaleGetLanguageCharacterDirection(loadedLanguage as CFString) == .rightToLeft
    }
    /// A test may name a folder of catalogues and the system's languages.
    nonisolated(unsafe) public static var directoryOverride: URL?
    nonisolated(unsafe) public static var systemLanguagesOverride: [String]?
    /// A seam, nil until a test sets it: what each translated text becomes
    /// as it is shown, given its message, the catalogue's context and source
    /// (the scenario adapter's widest and rtl variants change it, its screen
    /// checkpoint notes it).
    nonisolated(unsafe) public static var lengthen:
        (@Sendable (_ context: String, _ source: String, _ text: String) -> String)?
    static func lengthened(_ text: String, context: String = "7zpfm", source: String) -> String {
        lengthen?(context, source, text) ?? text
    }
    /// The system's languages, most preferred first.
    public static var systemLanguages: [String] { systemLanguagesOverride ?? Locale.preferredLanguages }
    public static var directory: URL {
        if let directoryOverride { return directoryOverride }
        // Bundle data belongs in Resources so code signing does not interpret
        // catalogues as nested code. Standalone developer tools use adjacent data.
        if Bundle.main.bundleURL.pathExtension == "app", let resources = Bundle.main.resourceURL {
            return resources.appendingPathComponent("translations", isDirectory: true)
        }
        return fileURL(Bundle.main.executablePath ?? CommandLine.arguments[0])
            .deletingLastPathComponent().appendingPathComponent("translations", isDirectory: true)
    }
    public init() {}
    deinit { zpf_catalogue_close(catalogue) }
    public func text(_ source: String, context: String = "7zpfm") -> String {
        lock.lock()
        defer { lock.unlock() }
        // The key's copy is small bookkeeping outside any operation: out of
        // memory ends 7zpfm at the fatal exit, never worded under this lock
        // (wording calls the lookup, which calls text again). A key holding a
        // NUL is in no catalogue: the source.
        let found = try? exitingOnOutOfMemory {
            try withEngineTexts([context, source]) { text in
                zpf_catalogue_text(catalogue, text[0], text[1]).map { String(cString: $0) }
            }
        }
        return found ?? source
    }
    /// One pass over the template: replacement data is never parsed or translated.
    public static func format(_ template: String, _ arguments: [String]) -> String {
        let pattern = try! NSRegularExpression(pattern: "%([1-9][0-9]*)")
        let ns = template as NSString
        var value = "", end = 0
        for match in pattern.matches(in: template, range: NSRange(location: 0, length: ns.length)) {
            value += ns.substring(with: NSRange(location: end, length: match.range.location - end))
            if let number = Int(ns.substring(with: match.range(at: 1))),
                arguments.indices.contains(number - 1)
            {
                value += arguments[number - 1]
            } else {
                value += ns.substring(with: match.range)
            }
            end = match.range.location + match.range.length
        }
        return value + ns.substring(from: end)
    }
    fileprivate static func emptyLoad() -> ZpfLanguageLoad {
        var load = ZpfLanguageLoad()
        load.struct_size = Int64(MemoryLayout<ZpfLanguageLoad>.size)
        return load
    }
    /// The language the core chooses for Lang as it was read (ZPFM_OK with
    /// its value, ZPFM_ERR_NOT_FOUND, or why it cannot be read: then the
    /// system's, as upstream) and the system's languages. True when a
    /// catalogue loaded.
    @discardableResult public func load(
        setting result: Int64, _ value: String?, directory: URL = NativeLocalisation.directory,
        systemLanguages: [String] = NativeLocalisation.systemLanguages
    ) -> Bool {
        let folder = CatalogueFolder(directory)
        var load = Self.emptyLoad()
        folder.request(setting: result, value, system: systemLanguages) { request in
            _ = zpf_language_load(request, &load)
        }
        let loadedLanguage = withUnsafeBytes(of: load.language) {
            String(cString: $0.bindMemory(to: CChar.self).baseAddress!)
        }
        let found = load.catalogue != nil
        lock.lock()
        zpf_catalogue_close(catalogue)
        catalogue = load.catalogue
        language = found ? loadedLanguage : "en"
        load.catalogue = nil
        loaded = load
        unlisted = folder.unlisted != 0 ? folder : nil
        lock.unlock()
        // The engine composes some text itself (the messages of extraction,
        // copies and archive updates, system errors, units): it uses this
        // catalogue too.
        if self === Self.shared {
            lock.lock()
            zpf_language_install(catalogue)
            lock.unlock()
        }
        return found
    }
    /// A language chosen by name ("" for the system's), as a saved Lang.
    @discardableResult public func load(
        _ preference: String, directory: URL = NativeLocalisation.directory,
        systemLanguages: [String] = NativeLocalisation.systemLanguages
    ) -> Bool {
        load(setting: ZPFM_OK, preference, directory: directory, systemLanguages: systemLanguages)
    }
    /// Startup: Lang as the store gives it.
    public func loadSavedPreference(
        directory: URL = NativeLocalisation.directory,
        systemLanguages: [String] = NativeLocalisation.systemLanguages
    ) {
        let value = SettingValue.read("Lang", ZPFM_SETTING_STRING)
        // A value that is not UTF-8 cannot be read either.
        let result = value.status == ZPFM_OK && value.text == nil ? ZPFM_ERR_DATA : value.status
        load(setting: result, value.text, directory: directory, systemLanguages: systemLanguages)
    }
    /// Upstream's "Error in Lang file" when the language's catalogue is there
    /// but could not be loaded: its title, and the catalogue and why; or when
    /// the folder of catalogues could not be listed (CatalogueFolder.listError).
    /// Nil when nothing failed.
    public var loadError: (title: String, text: String)? {
        lock.lock()
        var load = loaded
        let unlisted = self.unlisted
        lock.unlock()
        if let error = unlisted?.listError { return error }
        let text = coreText { zpf_language_load_error_text(&load, 1, $0, $1, $2, $3) }
        guard !text.isEmpty else { return nil }
        return (coreText { zpf_language_load_error_text(&load, 0, $0, $1, $2, $3) }, text)
    }
}

/// A folder of catalogues (7zpfm_<id>.ts) and the Lang setting, as the core
/// takes them (ZpfLanguageRequest).
public final class CatalogueFolder {
    public let directory: URL
    private var data: UnsafeMutableRawBufferPointer?
    /// Why the folder could not be listed (an errno value), or 0: it was
    /// listed, or it is absent (a developer program with no catalogues),
    /// which is English with no word.
    public private(set) var unlisted: Int32 = 0
    public init(_ directory: URL) { self.directory = directory }
    deinit { data?.deallocate() }
    /// The ids of the catalogues there, as upstream lists its Lang folder:
    /// every file named 7zpfm_<id>.ts, a folder's name left out; a file that
    /// cannot be read says why when it is read (ZpfCatalogueRead). None when
    /// the folder is absent, or cannot be listed (unlisted says why).
    public func ids() -> [String] {
        unlisted = 0
        let opened: (stream: UnsafeMutablePointer<DIR>?, error: Int32)
        do {
            // The path's copy is small, at startup or in Options, outside any
            // operation: out of memory ends 7zpfm at the fatal exit.
            opened = try exitingOnOutOfMemory { try withEngineText(directory.path) { (opendir($0), errno) } }
        } catch {
            unlisted = EINVAL  // a path holding a NUL names no folder
            return []
        }
        guard let stream = opened.stream else {
            if opened.error != ENOENT { unlisted = opened.error }
            return []
        }
        defer { closedir(stream) }
        var ids: [String] = []
        while true {
            errno = 0
            guard let entry = readdir(stream) else {
                let error = errno
                guard error == 0 else {
                    unlisted = error
                    return []
                }
                break
            }
            let name = withUnsafeBytes(of: entry.pointee.d_name) {
                String(cString: $0.bindMemory(to: CChar.self).baseAddress!)
            }
            if Int32(entry.pointee.d_type) != DT_DIR, name.hasPrefix("7zpfm_"), name.hasSuffix(".ts") {
                ids.append(String(name.dropFirst(6).dropLast(3)))
            }
        }
        return ids.sorted()
    }
    /// Upstream's "Error in Lang file" for a folder that could not be listed:
    /// its title, and the folder and, on the next line, the system's reason,
    /// as an item and its reason are listed. Nil when it was listed or is
    /// absent.
    public var listError: (title: String, text: String)? {
        guard unlisted != 0 else { return nil }
        // The title the core gives a catalogue that could not be loaded.
        var load = NativeLocalisation.emptyLoad()
        load.failure = ZPFM_ERR_READ
        let error = Int64(unlisted)
        return (
            coreText { zpf_language_load_error_text(&load, 0, $0, $1, $2, $3) },
            directory.path + "\n" + coreText { zpf_system_error_text(error, $0, $1, $2, $3) }
        )
    }
    private static let read: ZpfCatalogueRead = { user, id, data, size in
        guard let user, let id, let data, let size else { return ZPFM_ERR_INVALID_ARG }
        let folder = Unmanaged<CatalogueFolder>.fromOpaque(user).takeUnretainedValue()
        let url = folder.directory.appendingPathComponent("7zpfm_" + String(cString: id) + ".ts")
        // A catalogue is at most 16 MiB (zpf_catalogue_open): a larger file is not read.
        if let length = (try? FileManager.default.attributesOfItem(atPath: url.path))?[.size] as? NSNumber,
            length.int64Value > Int64(16) << 20
        {
            return ZPFM_ERR_DATA
        }
        let bytes: Data
        do {
            bytes = try Data(contentsOf: url)
        } catch let error as CocoaError where error.code == .fileReadNoSuchFile {
            return ZPFM_ERR_NOT_FOUND
        } catch let error as CocoaError where error.code == .fileReadNoPermission {
            return ZPFM_ERR_ACCESS
        } catch {
            return ZPFM_ERR_READ
        }
        folder.data?.deallocate()
        let buffer = UnsafeMutableRawBufferPointer.allocate(byteCount: max(bytes.count, 1), alignment: 1)
        bytes.copyBytes(to: buffer)
        folder.data = buffer
        data.pointee = UnsafePointer(buffer.baseAddress!.assumingMemoryBound(to: CChar.self))
        size.pointee = Int64(bytes.count)
        return ZPFM_OK
    }
    /// Calls body with the request for these catalogues (a folder that cannot
    /// be listed gives none: unlisted).
    public func request(
        setting result: Int64, _ value: String?, system: [String],
        _ body: (UnsafePointer<ZpfLanguageRequest>) -> Void
    ) {
        let ids = self.ids()
        // The saved setting and the language identifiers, copied at startup
        // or in Options, outside any operation: out of memory ends 7zpfm at
        // the fatal exit. Nothing else fails: none holds a NUL (the settings
        // file's text, file names and the system's languages hold none).
        try! exitingOnOutOfMemory {
            try withEngineTexts([value ?? ""] + ids + system) { strings in
                var available = Array(strings[1..<(1 + ids.count)])
                var languages = Array(strings[(1 + ids.count)...])
                available.withUnsafeMutableBufferPointer { available in
                    languages.withUnsafeMutableBufferPointer { languages in
                        var request = ZpfLanguageRequest()
                        request.struct_size = Int64(MemoryLayout<ZpfLanguageRequest>.size)
                        request.setting_result = result
                        request.setting = strings[0]
                        request.system = UnsafePointer(languages.baseAddress)
                        request.system_count = Int64(languages.count)
                        request.available = UnsafePointer(available.baseAddress)
                        request.available_count = Int64(available.count)
                        request.read = Self.read
                        request.user = Unmanaged.passUnretained(self).toOpaque()
                        withExtendedLifetime(self) { body(&request) }
                    }
                }
            }
        }
    }
}

/// Only application-owned source templates are passed here. Data stays literal.
public func L(_ source: String, _ arguments: String...) -> String {
    NativeLocalisation.format(
        NativeLocalisation.lengthened(NativeLocalisation.shared.text(source), source: source), arguments)
}

/// Exact Qt dialog-context source keys. AppKit has no ampersand mnemonics;
/// remove their markers before inserting literal arguments, preserving &&.
public func LD(_ source: String, _ arguments: String...) -> String {
    dialogText(source, context: "QDialog", arguments: arguments)
}

/// Extraction uses its own Qt meta-object context, not QDialog.
public func LE(_ source: String, _ arguments: String...) -> String {
    dialogText(source, context: "ZpfExtractDialog", arguments: arguments)
}

private func dialogText(_ source: String, context: String, arguments: [String]) -> String {
    NativeLocalisation.format(
        NativeLocalisation.lengthened(
            NativeLocalisation.caption(
                NativeLocalisation.shared.text(source, context: context)), context: context, source: source),
        arguments)
}

extension NativeLocalisation {
    /// AppKit does not display ampersand mnemonic markers. Preserve escaped &&.
    public static func caption(_ text: String) -> String {
        // CJK translations append Qt mnemonics instead of inserting them into
        // words. Remove the entire suffix before a colon or at a caption's end
        // (including its ellipsis), before substitution can introduce file data.
        let suffix = try! NSRegularExpression(pattern: #" ?\(&[A-Za-z0-9]\)(?=[:：]|(?:\.\.\.|…)?$)"#)
        let text = suffix.stringByReplacingMatches(
            in: text, range: NSRange(text.startIndex..., in: text), withTemplate: "")
        var caption = "", marker = false
        for character in text {
            if character == "&" {
                if marker {
                    caption.append(character)
                    marker = false
                } else {
                    marker = true
                }
            } else {
                caption.append(character)
                marker = false
            }
        }
        return caption
    }
}

/// Text the core words in the user's language: fill gets the lookup, its
/// user, a buffer and its capacity, and is called to size the text and again
/// to fill it. Empty when there is none or it fails. Out of memory, the core's
/// or the lookup's copy of its words, ends 7zpfm at the fatal exit
/// (outOfMemoryExit), as the Linux layer's read throws std::bad_alloc: an
/// operation's text whose failure ends the operation reads it with
/// coreTextResult.
public func coreText(
    _ fill: (ZpfTextLookup?, UnsafeMutableRawPointer?, UnsafeMutablePointer<CChar>?, Int64) -> Int64
) -> String {
    let read = coreTextResult(fill)
    if read.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
    return read.text
}

/// The core's text and how its wording went: ZPFM_OK, or the core's failure
/// (ZPFM_ERR_NO_MEM when it ran out of memory, or when the lookup could not
/// copy its words), with no text. Text that changed between its size and its
/// words (text read from disk can) is read again.
public func coreTextResult(
    _ fill: (ZpfTextLookup?, UnsafeMutableRawPointer?, UnsafeMutablePointer<CChar>?, Int64) -> Int64
) -> (text: String, result: Int64) {
    let lookup = NativeTextLookup()
    return withExtendedLifetime(lookup) {
        let read = sizedText { buffer, capacity in
            fill(NativeTextLookup.callback, lookup.user, buffer, capacity)
        }
        return lookup.exhausted ? ("", ZPFM_ERR_NO_MEM) : read
    }
}

/// A sentence both frontends show, in the core's words (zpf_frontend_text):
/// first and second fill %1 and %2.
public func frontendText(_ id: Int64, _ first: String = "", _ second: String = "") -> String {
    engineWords([first, second]) { text in
        coreText { zpf_frontend_text(id, text[0], text[1], $0, $1, $2, $3) }
    }
}

/// An operation's progress window title in the core's words
/// (zpf_operation_title_text): a hash inside an archive is its method's name.
public func operationTitle(_ operation: Int64, method: String? = nil) -> String {
    engineWords([method]) { text in
        coreText { zpf_operation_title_text(operation, text[0], nil, $0, $1, $2, $3) }
    }
}

/// The status bar's words around zpf_display_status's numbers, in the core's
/// words (zpf_display_status_text): a warning in the count's place; nil is a
/// pane showing nothing.
public func displayStatusText(_ status: ZpfDisplayStatus?, _ part: Int64, warning: String = "") -> String {
    engineWords([warning]) { text in
        coreText { lookup, user, out, capacity in
            guard var shown = status else {
                return zpf_display_status_text(nil, part, text[0], nil, lookup, user, out, capacity)
            }
            return zpf_display_status_text(&shown, part, text[0], nil, lookup, user, out, capacity)
        }
    }
}

/// A window's title as it shows: laid out right to left, one whose words are
/// right to left but whose first letter is not ("7-Zip: ..." in Arabic)
/// begins with a right-to-left mark (U+200F), its leading left-to-right text
/// in a left-to-right isolate (U+2066 ... U+2069), as Qt's zpfWindowTitle:
/// the title takes a line's direction from its first letter, and the isolate
/// keeps "7-Zip" from reading "Zip-7". The run's direction rule checks every
/// title it draws. ponytail: right-to-left letters by Unicode block, as the
/// core's zpf::right_to_left, not Bidi_Class.
public func nativeWindowTitle(_ text: String) -> String {
    guard NativeLocalisation.shared.isRightToLeft else { return text }
    let scalars = text.unicodeScalars
    var left = false
    var end = scalars.startIndex  // after the leading left-to-right text's last letter or digit
    for at in scalars.indices {
        let scalar = scalars[at], c = scalar.value
        if (0x590...0x8ff).contains(c) || (0xfb1d...0xfdff).contains(c) || (0xfe70...0xfeff).contains(c)
            || (0x10800...0x10fff).contains(c) || (0x1e800...0x1efff).contains(c) || c == 0x200f
        {
            guard left else { return text }
            return "\u{200F}\u{2066}" + String(scalars[..<end]) + "\u{2069}" + String(scalars[end...])
        }
        left = left || scalar.properties.isAlphabetic
        if scalar.properties.isAlphabetic || scalar.properties.numericType != nil {
            end = scalars.index(after: at)
        }
    }
    return text
}

/// A result's reason in the user's words: the core's table. A presentation
/// helper's -1 and -2 are the same invalid argument and failed allocation.
public func resultText(_ code: Int64) -> String {
    coreText { zpf_result_text(code, $0, $1, $2, $3) }
}

/// Synchronous internal C text seam, with caller-owned scratch and snapshot lifetime.
public final class NativeTextLookup {
    private var scratch: UnsafeMutablePointer<CChar>?
    /// Whether a lookup's words could not be copied (out of memory), set
    /// without allocating: the core went on with the English source, so its
    /// text is not the user's.
    public private(set) var exhausted = false
    public init() {}
    deinit { free(scratch) }
    public var user: UnsafeMutableRawPointer { Unmanaged.passUnretained(self).toOpaque() }
    public static let callback: ZpfTextLookup = { user, source, argument in
        guard let user, let source else { return nil }
        let owner = Unmanaged<NativeTextLookup>.fromOpaque(user).takeUnretainedValue()
        let key = String(cString: source)
        let template = NativeLocalisation.lengthened(NativeLocalisation.shared.text(key), source: key)
        let value = argument.map { NativeLocalisation.format(template, [String(cString: $0)]) } ?? template
        free(owner.scratch)
        // The copy's failure is unworded: wording it would call this lookup again.
        owner.scratch = try? engineTextCopy(value)
        if owner.scratch == nil { owner.exhausted = true }
        return owner.scratch.map { UnsafePointer($0) }
    }
}

/// Exact shared menu key, with the established native English spelling on fallback.
public func LM(_ source: String, fallback: String) -> String {
    let translated = NativeLocalisation.shared.text(source)
    return NativeLocalisation.lengthened(
        translated == source ? fallback : NativeLocalisation.caption(translated), source: source)
}

/// Qt's shell-style context actions have a distinct translation context.
public func LS(_ source: String, _ arguments: String...) -> String {
    dialogText(source, context: "ZpfSevenZipMenu", arguments: arguments)
}
