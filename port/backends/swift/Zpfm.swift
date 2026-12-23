import CZpfm
import Darwin
import Foundation

/// Owned copies of the C seam's values. Unsigned bits stay unsigned.
public enum Property: Equatable {
    case none, boolean(Bool), signed(Int64), unsigned(UInt64), text(String), bytes([UInt8])

    public init(copying prop: ZpfmProp) throws {
        switch prop.kind {
        case ZPFM_KIND_NONE: self = .none
        case ZPFM_KIND_BOOL: self = .boolean(prop.v.i64 != 0)
        case ZPFM_KIND_I64: self = .signed(prop.v.i64)
        case ZPFM_KIND_U64: self = .unsigned(UInt64(bitPattern: prop.v.i64))
        case ZPFM_KIND_STR:
            guard let ptr = prop.v.str else { throw EngineError.contract(L("Null string property")) }
            self = .text(String(cString: ptr))
        case ZPFM_KIND_BYTES:
            guard let count = Int(exactly: prop.v.bytes.len), count >= 0,
                count == 0 || prop.v.bytes.ptr != nil
            else {
                throw EngineError.contract(L("Invalid byte property"))
            }
            self = .bytes(
                Array(
                    UnsafeBufferPointer(
                        start: prop.v.bytes.ptr?.assumingMemoryBound(to: UInt8.self), count: count)))
        default: throw EngineError.contract(L("Unknown property kind %1", String(describing: prop.kind)))
        }
    }

    /// Reads a property through the caller text buffer (ZPFM_TEXT_RESULT): text
    /// is copied while the buffer is pinned, retrying once at the reported capacity.
    /// In kept storage, reused and grown, when one is given.
    public static func read(
        _ read: (UnsafeMutablePointer<ZpfmProp>, UnsafeMutablePointer<CChar>, Int64) -> Int64,
        in kept: TextStorage? = nil,
        convert: (ZpfmProp) throws -> Property = { try Property(copying: $0) },
        check: (Int64) throws -> Void
    ) throws -> Property {
        var capacity = max(256, kept?.capacity ?? 0)
        for _ in 0..<2 {
            let (result, property) = try withTextStorage(kept, capacity) { storage in
                var value = ZpfmProp()
                let result = read(&value, storage, capacity)
                return (result, result == ZPFM_OK ? try convert(value) : nil)
            }
            if result > 0 {
                capacity = result
                continue
            }
            try check(result)
            if let property { return property }
        }
        try check(ZPFM_ERR_INTERNAL)  // the value cannot grow between two reads
        return .none
    }
}

/// A settings read through the caller text buffer (ZPFM_TEXT_RESULT). Text and
/// bytes are copied out while the buffer is pinned; text is nil when the stored
/// STRING is not valid UTF-8.
public struct SettingValue {
    public var status: Int64
    public var number: Int64 = 0
    public var text: String?
    public var bytes: [UInt8] = []

    public static func read(_ key: String, _ type: Int64) -> SettingValue {
        var capacity: Int64 = type == ZPFM_SETTING_STRING || type == ZPFM_SETTING_BLOB ? 256 : 0
        for _ in 0..<2 {
            var buffer = [CChar](repeating: 0, count: Int(capacity))
            var read = SettingValue(status: ZPFM_ERR_INTERNAL)
            read.status = buffer.withUnsafeMutableBufferPointer { storage in
                var value = ZpfmSetting()
                let status = engineResult([key]) {
                    zpfm_settings_get($0[0], type, &value, storage.baseAddress, capacity)
                }
                guard status == ZPFM_OK else { return status }
                read.number = value.number
                if type == ZPFM_SETTING_STRING {
                    read.text = value.text.flatMap { String(validatingCString: $0) }
                }
                if type == ZPFM_SETTING_BLOB, let bytes = value.bytes, value.size > 0 {
                    read.bytes = Array(UnsafeBufferPointer(start: bytes, count: Int(value.size)))
                }
                return status
            }
            guard read.status > 0 else { return read }
            capacity = read.status
        }
        return SettingValue(status: ZPFM_ERR_INTERNAL)  // the value cannot grow between two reads
    }
}

/// The process's end when a small allocation that has to work fails outside
/// an operation (a window, menus, settings), as the core's
/// zpf::out_of_memory_exit (core/os/fatal_exit.hpp): the same fixed,
/// untranslated line on stderr, written with write(2), then _Exit with the
/// same status, with no alert and nothing else allocated. A short write goes
/// on from where it stopped and a signal retries; any other failure leaves the
/// line unwritten, and the end is the same.
public func outOfMemoryExit() -> Never {
    let message: StaticString = "7zpfm: out of memory\n"
    var at = message.utf8Start
    var left = message.utf8CodeUnitCount
    while left > 0 {
        let written = write(STDERR_FILENO, at, left)
        if written > 0 {
            at += written
            left -= written
        } else if written < 0 && errno == EINTR {
            continue
        } else {
            break
        }
    }
    _Exit(1)
}

/// make's value; a failure to allocate (ZPFM_ERR_NO_MEM) ends 7zpfm at the
/// fatal exit (outOfMemoryExit), and any other failure is thrown.
public func exitingOnOutOfMemory<T>(_ make: () throws -> T) rethrows -> T {
    do {
        return try make()
    } catch let error as EngineError where error.code == ZPFM_ERR_NO_MEM {
        outOfMemoryExit()
    }
}

extension EngineError {
    /// A failure with its code's own text.
    public init(code: Int64) {
        self.init(code: code, description: L(String(cString: zpfm_strerror(code))))
    }
}

public struct EngineError: Error, CustomStringConvertible {
    public let code: Int64
    private let words: String?
    /// The failure in the user's words: as it was made, or, for one made
    /// unworded, its code's reason, worded where it is shown.
    public var description: String { words ?? resultText(code) }
    /// Why a file did not open as an archive, in upstream's words, when the
    /// engine could tell (ZPFM_ERR_NO_FORMAT); otherwise empty.
    public var openErrors = ""
    /// The engine's detail the description ends with (zpfm_last_message), or
    /// empty: what an open's failure adds (zpf_open_failure_text).
    public var detail = ""
    /// A seam, nil until a test sets it: whether the copy of a text bound for
    /// C (withEngineTexts, engineTextCopy) fails, as out of memory, before
    /// it is made.
    nonisolated(unsafe) public static var copyFailure: ((String) -> Bool)?

    public init(code: Int64, description: String) {
        self.code = code
        words = description
    }
    private init(unworded code: Int64) {
        self.code = code
        words = nil
    }
    /// A failure of the text conversion (withEngineTexts, engineTextCopy),
    /// made without words: wording it calls the lookup, which converts its
    /// own texts and, inside NativeLocalisation.text, waits on the lock the
    /// caller holds. Its description words it where it is shown.
    static func unworded(_ code: Int64) -> EngineError { EngineError(unworded: code) }

    static func contract(_ message: String) -> EngineError {
        EngineError(code: ZPFM_ERR_INTERNAL, description: message)
    }

    static func check(_ code: Int64, context: OpaquePointer? = nil) throws {
        guard code != ZPFM_OK else { return }
        var message = L(String(cString: zpfm_strerror(code)))
        var said = ""
        let lookup = NativeTextLookup()
        defer { withExtendedLifetime(lookup) {} }
        if let context {
            let size = zpf_last_message_text(context, NativeTextLookup.callback, lookup.user, nil, 0)
            // The detail goes when its storage cannot be had; the failure stays.
            if size > 0,
                let detail = try? withEngineStorage(
                    size, of: CChar.self,
                    { buffer -> String in
                        _ = zpf_last_message_text(
                            context, NativeTextLookup.callback, lookup.user, buffer, size)
                        return String(cString: buffer)
                    }), !detail.isEmpty
            {
                message += ": " + detail
                said = detail
            }
        }
        var failure = EngineError(code: code, description: message)
        failure.detail = said
        if let context, code == ZPFM_ERR_NO_FORMAT { failure.openErrors = openErrorsText(context, nil) }
        throw failure
    }
}

/// Storage for text or items whose size the engine gives (ZPFM_TEXT_RESULT,
/// a selection's count): allocated so that a failure is out of memory, said
/// as every other allocation's is, never a trap; zeroed, and freed
/// after body. The core caps archive text at 128 KiB.
public func withEngineStorage<Element, Result>(
    _ count: Int64, of type: Element.Type, _ body: (UnsafeMutablePointer<Element>) throws -> Result
) throws -> Result {
    guard count > 0, count <= Int64(Int.max / MemoryLayout<Element>.stride),
        let raw = zpf_swift_storage(Int(count), MemoryLayout<Element>.stride)
    else {
        throw EngineError(
            code: ZPFM_ERR_NO_MEM, description: L(String(cString: zpfm_strerror(ZPFM_ERR_NO_MEM))))
    }
    defer { free(raw) }
    return try body(raw.bindMemory(to: Element.self, capacity: Int(count)))
}

/// Storage kept across reads of texts in the caller buffer convention
/// (ZPFM_TEXT_RESULT), as a listing reads its cells and items through one:
/// grown when a read asks for more, never shrunk, freed with it. A text read
/// into it lasts until its next read. Growing that fails is out of memory,
/// thrown as withEngineStorage's.
public final class TextStorage {
    fileprivate private(set) var storage: UnsafeMutablePointer<CChar>?
    fileprivate private(set) var capacity: Int64 = 0
    public init() {}
    deinit { free(storage) }
    /// The storage, of at least size bytes.
    fileprivate func reserve(_ size: Int64) throws -> UnsafeMutablePointer<CChar> {
        if let storage, size <= capacity { return storage }
        guard size > 0, size <= Int64(Int.max), let raw = zpf_swift_storage(Int(size), 1) else {
            throw EngineError(code: ZPFM_ERR_NO_MEM)
        }
        free(storage)
        let grown = raw.bindMemory(to: CChar.self, capacity: Int(size))
        (storage, capacity) = (grown, size)
        return grown
    }
}

/// body with storage of capacity bytes: kept, grown to it, or for this read
/// only (withEngineStorage).
private func withTextStorage<Result>(
    _ kept: TextStorage?, _ capacity: Int64, _ body: (UnsafeMutablePointer<CChar>) throws -> Result
) throws -> Result {
    guard let kept else { return try withEngineStorage(capacity, of: CChar.self, body) }
    return try body(kept.reserve(capacity))
}

/// Texts kept end to end in one buffer and found by their position, as a
/// listing keeps every row's cells: no container or text of their own, a
/// text made when it is asked for. The buffer doubles as texts are added;
/// growing it fails as out of memory, thrown as withEngineStorage's (the
/// texts are as many and as long as the folder's items make them).
public final class TextRun {
    private var storage: UnsafeMutablePointer<CChar>?
    private var capacity = 0
    private var ends: [Int] = []
    public init(reserving count: Int = 0) { ends.reserveCapacity(count) }
    deinit { free(storage) }
    public var count: Int { ends.count }
    public subscript(position: Int) -> String {
        let start = position == 0 ? 0 : ends[position - 1]
        return String(
            decoding: UnsafeRawBufferPointer(
                start: storage.map { $0 + start }, count: ends[position] - start),
            as: UTF8.self)
    }
    /// Room for size more bytes after the texts.
    private func room(_ size: Int) throws -> UnsafeMutablePointer<CChar> {
        let used = ends.last ?? 0
        if storage == nil || size > capacity - used {
            let (needed, overflow) = used.addingReportingOverflow(size)
            let grown = overflow ? 0 : max(needed, 4096, capacity > Int.max / 2 ? needed : capacity * 2)
            guard grown > 0, let raw = zpf_swift_storage(grown, 1) else {
                throw EngineError(code: ZPFM_ERR_NO_MEM)
            }
            let moved = raw.bindMemory(to: CChar.self, capacity: grown)
            if let storage {
                moved.update(from: storage, count: used)
                free(storage)
            }
            (storage, capacity) = (moved, grown)
        }
        return storage! + used
    }
    /// Appends text's bytes.
    public func append(_ text: String) throws {
        var text = text
        try text.withUTF8 { bytes in
            let at = try room(bytes.count)
            if let base = bytes.baseAddress {
                UnsafeMutableRawPointer(at).copyMemory(from: base, byteCount: bytes.count)
            }
            ends.append((ends.last ?? 0) + bytes.count)
        }
    }
    /// Appends a text ended by its NUL; nil appends an empty one.
    public func append(_ text: UnsafePointer<CChar>?) throws {
        let size = text.map { strlen($0) } ?? 0
        let at = try room(size)
        if let text { at.update(from: text, count: size) }
        ends.append((ends.last ?? 0) + size)
    }
    /// Appends a time as displayTime words it, formatted in place.
    public func appendTime(_ ticks: UInt64, precision: Int64, tail: Int64, level: Int64, utc: Bool) throws {
        let at = try room(64)
        let size = zpf_display_time(ticks, precision, tail, level, utc ? 1 : 0, at, 64)
        ends.append((ends.last ?? 0) + (size > 0 && size <= 64 ? strlen(at) : 0))
    }
}

/// A text the C interface gives in the buffer convention (zpfm_text.h), read
/// at the size the engine says it needs: fill is called with no buffer to
/// size the text, then with a buffer of that size, and again when the text
/// changed in between (text read from disk can). The engine's failure, or
/// ZPFM_ERR_NO_MEM when the buffer cannot be had, comes with no text. Every
/// text the frontend reads at a size goes through here (frontend_text_check).
public func sizedText(_ fill: (UnsafeMutablePointer<CChar>?, Int64) -> Int64) -> (text: String, result: Int64)
{
    var outcome: (text: String, result: Int64) = ("", ZPFM_ERR_INTERNAL)
    for _ in 0..<4 {
        let size = fill(nil, 0)
        guard size > 1 else { return ("", min(size, ZPFM_OK)) }
        let read = try? withEngineStorage(size, of: CChar.self) { buffer -> (text: String, result: Int64) in
            let filled = fill(buffer, size)
            guard filled == size else { return ("", filled < 0 ? filled : ZPFM_ERR_INTERNAL) }
            return (String(cString: buffer), ZPFM_OK)
        }
        outcome = read ?? ("", ZPFM_ERR_NO_MEM)
        guard outcome.result == ZPFM_ERR_INTERNAL else { return outcome }
    }
    return outcome
}

/// Words the C interface gives one after another, each ending in NUL, with
/// their number (zpf_command_split's convention), read at the size it says
/// they need: fill(buffer, capacity, &count), and read once again when they
/// changed in between (a setting rewritten meanwhile can). The engine's
/// failure at either call, ZPFM_ERR_NO_MEM when the buffer cannot be had, or
/// ZPFM_ERR_CHANGED when they changed again, comes with no words.
public func sizedWords(_ fill: (UnsafeMutablePointer<CChar>?, Int64, inout Int64) -> Int64) -> (
    words: [String], result: Int64
) {
    for _ in 0..<2 {
        var count: Int64 = 0
        let size = fill(nil, 0, &count)
        guard size >= 0 else { return ([], size) }
        guard size > 0, count > 0 else { return ([], ZPFM_OK) }
        var filled: Int64 = 0
        let read = try? withEngineStorage(size, of: CChar.self) { buffer -> [String] in
            filled = fill(buffer, size, &count)
            guard filled == size else { return [] }
            var words: [String] = [], at = 0
            for _ in 0..<count where at < Int(size) {
                words.append(String(cString: buffer + at))
                at += strlen(buffer + at) + 1
            }
            return words
        }
        guard let read else { return ([], ZPFM_ERR_NO_MEM) }
        if filled == size { return (read, ZPFM_OK) }
        if filled < 0 { return ([], filled) }
    }
    return ([], ZPFM_ERR_CHANGED)
}

/// A size as upstream's panel shows it (zpf_display_size), nil when it cannot
/// be formatted. Drawn for every row: formatted in a buffer any size fits
/// (32 bytes), not read at its size.
public func displaySize(_ bytes: UInt64) -> String? {
    var text = [CChar](repeating: 0, count: 32)
    guard zpf_display_size(bytes, &text, 32) > 0 else { return nil }
    return text.withUnsafeBufferPointer { String(cString: $0.baseAddress!) }
}

/// A time as upstream's panel shows it (zpf_display_time); empty when it
/// cannot be formatted. Drawn for every row: formatted in a buffer any time
/// fits (64 bytes).
public func displayTime(_ ticks: UInt64, precision: Int64, tail: Int64, level: Int64, utc: Bool) -> String {
    var text = [CChar](repeating: 0, count: 64)
    let size = zpf_display_time(ticks, precision, tail, level, utc ? 1 : 0, &text, 64)
    guard size > 0 && size <= 64 else { return "" }
    return text.withUnsafeBufferPointer { String(cString: $0.baseAddress!) }
}

/// Room for a text an operation writes once beside its result, which cannot
/// be asked for again at a larger size: a message (a path and its reason) or a
/// path it made. A longer message is left empty (zpfm_text.h), for the result's
/// own words.
public let engineMessageCapacity: Int64 = 65536

/// body gets that room, or capacity where a contract bounds the text (a
/// path's PATH_MAX + 1); its value and the text it wrote.
public func withEngineMessage<R>(
    capacity: Int64 = engineMessageCapacity, _ body: (UnsafeMutablePointer<CChar>, Int64) throws -> R
) throws -> (value: R, message: String) {
    try withEngineStorage(capacity, of: CChar.self) { buffer in
        let value = try body(buffer, capacity)
        return (value, String(cString: buffer))
    }
}

/// Text bound for C (docs/abi.md): C takes a NUL as the end of a text, so a
/// text holding one is refused with ZPFM_ERR_TEXT_NUL rather than passed on
/// cut there; that refusal and out of memory are thrown unworded
/// (EngineError.unworded), in the core's words where they are shown. Every
/// string the frontend hands to C becomes a C string here
/// (the project's tests check it). body gets one C string
/// per text (nil for a nil text), alive until it returns; the array serves
/// too where C takes a list (const char *const *).
public func withEngineTexts<R>(_ texts: [String?], _ body: ([UnsafePointer<CChar>?]) throws -> R) throws -> R
{
    if texts.contains(where: { $0?.utf8.contains(0) == true }) {
        throw EngineError.unworded(ZPFM_ERR_TEXT_NUL)
    }
    var copies: [UnsafeMutablePointer<CChar>?] = []
    defer { copies.forEach { free($0) } }
    for text in texts {
        guard let text else {
            copies.append(nil)
            continue
        }
        guard EngineError.copyFailure?(text) != true, let copy = strdup(text) else {
            throw EngineError.unworded(ZPFM_ERR_NO_MEM)
        }
        copies.append(copy)
    }
    return try body(copies.map { $0.map { UnsafePointer($0) } })
}

/// body's text, or why a text could not become a C string (a NUL, out of
/// memory), in the core's words.
public func engineWords(_ texts: [String?], _ body: ([UnsafePointer<CChar>?]) -> String) -> String {
    do {
        return try withEngineTexts(texts, body)
    } catch {
        return String(describing: error)
    }
}

/// One text, as engineWords.
public func engineWords(_ text: String, _ body: (UnsafePointer<CChar>) -> String) -> String {
    do {
        return try withEngineText(text, body)
    } catch {
        return String(describing: error)
    }
}

/// body's read, or no text and why a text could not become a C string.
public func engineRead(
    _ texts: [String?], _ body: ([UnsafePointer<CChar>?]) -> (text: String, result: Int64)
) -> (text: String, result: Int64) {
    do {
        return try withEngineTexts(texts, body)
    } catch let error as EngineError {
        return ("", error.code)
    } catch {
        return ("", ZPFM_ERR_INTERNAL)
    }
}

/// A system call on a path: body's answer, or failed with errno set (EINVAL
/// for a NUL, ENOMEM) when the path cannot become a C string.
public func systemCall<R>(_ path: String, failed: R, _ body: (UnsafePointer<CChar>) -> R) -> R {
    do {
        return try withEngineText(path, body)
    } catch let error as EngineError {
        errno = error.code == ZPFM_ERR_NO_MEM ? ENOMEM : EINVAL
        return failed
    } catch {
        errno = EINVAL
        return failed
    }
}

/// A C string the caller keeps and frees (free), made as withEngineTexts makes
/// one: a text holding a NUL throws ZPFM_ERR_TEXT_NUL.
public func engineTextCopy(_ text: String) throws -> UnsafeMutablePointer<CChar> {
    try withEngineText(text) { pointer in
        guard let copy = strdup(pointer) else { throw EngineError.unworded(ZPFM_ERR_NO_MEM) }
        return copy
    }
}

/// A text's bytes with their length, a NUL inside included, for a C call that
/// takes the length and refuses a NUL in its own words (a comment, a
/// password); a NUL follows them too.
public func withEngineBytes<R>(_ text: String, _ body: (UnsafePointer<CChar>?, Int64) throws -> R) rethrows
    -> R
{
    let bytes = Array(text.utf8) + [0]
    return try bytes.withUnsafeBufferPointer { buffer in
        try buffer.withMemoryRebound(to: CChar.self) { try body($0.baseAddress, Int64($0.count - 1)) }
    }
}

/// Several texts' bytes with their lengths, a NUL inside each included and one
/// after each, for a C call that takes the lengths and refuses a NUL in its own
/// words (a settings commit); nil for a nil text, with length 0.
public func withEngineByteList<R>(
    _ texts: [String?], _ body: ([UnsafePointer<CChar>?], [Int64]) throws -> R
) rethrows -> R {
    var storage: [CChar] = []
    var places: [(at: Int, length: Int)] = []
    for text in texts {
        guard let text else {
            places.append((-1, 0))
            continue
        }
        places.append((storage.count, text.utf8.count))
        storage += text.utf8.map { CChar(bitPattern: $0) } + [0]
    }
    return try storage.withUnsafeBufferPointer { base in
        try body(
            places.map { $0.at < 0 ? nil : base.baseAddress! + $0.at }, places.map { Int64($0.length) })
    }
}

/// Whether a password field's text holds a NUL, which every password field
/// refuses in upstream's words (ZPF_ARCHIVE_PASSWORD_NUL), as the core checks
/// it: with its length, so the NUL is seen.
public func passwordHoldsNul(_ password: String) -> Bool {
    withEngineBytes(password) { zpf_archive_password_check_text(nil, nil, $0, $1) }
        == ZPF_ARCHIVE_PASSWORD_NUL
}

/// Whether a text reaches C whole: it holds no NUL (withEngineTexts).
public func isEngineText(_ text: String) -> Bool {
    !text.utf8.contains(0)
}

/// A path's file URL, each name as it is spelled. Foundation's
/// URL(fileURLWithPath:) spells a composed letter decomposed ("é" as "e" and
/// U+0301), and the URL's path, lastPathComponent and absoluteString, and
/// the system's calls it is handed to, take that spelling, a byte longer for
/// each such letter. A URL made from the path's bytes keeps them. As
/// Foundation's, it is a folder's URL for a path that ends in "/" or names a
/// folder (a link to one does not). A URL's appendingPathComponent,
/// standardizedFileURL and resolvingSymlinksInPath respell as well: join
/// names as text first (os_edge_check).
public func fileURL(_ path: String) -> URL {
    // A NUL, which no path holds, would end the bytes early: Foundation's
    // own URL, which the system refuses.
    guard isEngineText(path) else { return URL(fileURLWithPath: path) }
    return withEngineBytes(path) { bytes, _ in
        var info = stat()
        let folder = path.hasSuffix("/") || (lstat(bytes, &info) == 0 && info.st_mode & S_IFMT == S_IFDIR)
        return URL(fileURLWithFileSystemRepresentation: bytes!, isDirectory: folder, relativeTo: nil)
    }
}

/// A path the system hands over (a document to open, a service's or a
/// pasteboard's file, a drop, a chooser's answer), each name as its folder
/// stores it. The system delivers a composed letter decomposed ("é" as "e"
/// and U+0301; Launch Services does for a document), and may give a name in
/// other letter case: the file system takes either for the item, and lists
/// the stored one, which a pane's rows are matched by and new names are made
/// from. A name is taken from the file system only where it names the same
/// item beside the given one (a volume's root answers with the volume's
/// name); a part that is not there, and all after it, stay as given, as do
/// "." and "..", empty parts and a path that is not absolute or holds a NUL.
public func storedPath(_ path: String) -> String {
    guard path.hasPrefix("/") else { return path }
    // An item as the file system tells it from another; nil when it is not there.
    func item(_ path: String) -> (dev_t, ino_t)? {
        var info = stat()
        return systemCall(path, failed: -1) { lstat($0, &info) } == 0 ? (info.st_dev, info.st_ino) : nil
    }
    var stored = ""
    for part in path.split(separator: "/", omittingEmptySubsequences: false).dropFirst() {
        let folder = stored
        stored += "/" + part
        guard !part.isEmpty, part != ".", part != "..", let name = storedName(stored),
            !name.utf8.elementsEqual(part.utf8), let given = item(stored),
            let found = item(folder + "/" + name), given == found
        else { continue }
        stored = folder + "/" + name
    }
    return stored
}

/// The name the file system stores for the item at path (a link's own), or
/// nil when it cannot be asked (the item is not there).
private func storedName(_ path: String) -> String? {
    var request = attrlist()
    request.bitmapcount = UInt16(ATTR_BIT_MAP_COUNT)
    request.commonattr = attrgroup_t(ATTR_CMN_NAME)
    // The answer: its length, where the name starts from that field and how
    // long it is with its NUL, then the name (a name is 255 bytes at most,
    // 765 where a volume counts UTF-16 units).
    let head = MemoryLayout<UInt32>.size, reference = MemoryLayout<attrreference_t>.size
    let size = head + reference + 1024
    var answer = [UInt8](repeating: 0, count: size)
    guard
        systemCall(path, failed: -1, { getattrlist($0, &request, &answer, size, UInt32(FSOPT_NOFOLLOW)) })
            == 0
    else { return nil }
    return answer.withUnsafeBytes { bytes in
        let name = bytes.loadUnaligned(fromByteOffset: head, as: attrreference_t.self)
        let start = head + Int(name.attr_dataoffset), length = Int(name.attr_length)
        guard start >= head + reference, length > 0, start + length <= bytes.count else { return nil }
        return String(decoding: bytes[start..<start + length - 1], as: UTF8.self)
    }
}

/// One text, as withEngineTexts.
public func withEngineText<R>(_ text: String, _ body: (UnsafePointer<CChar>) throws -> R) throws -> R {
    try withEngineTexts([text]) { pointers in
        guard let pointer = pointers.first ?? nil else { throw EngineError.unworded(ZPFM_ERR_INTERNAL) }
        return try body(pointer)
    }
}

/// Where the free space of path (Route.spacePath's) is read
/// (zpf_space_existing): the nearest path at or above it that exists, which
/// the system takes whole; "" for none. It reads the file system, which a
/// hung mount blocks: off the main thread.
public func spaceExisting(_ path: String) -> String {
    (try? withEngineText(path) { path in sizedText { zpf_space_existing(path, $0, $1) }.text }) ?? ""
}

/// For a C call that answers a result: its result, or the reason a text could
/// not become a C string (ZPFM_ERR_TEXT_NUL, ZPFM_ERR_NO_MEM).
public func engineResult(_ texts: [String?], _ body: ([UnsafePointer<CChar>?]) -> Int64) -> Int64 {
    do {
        return try withEngineTexts(texts, body)
    } catch let error as EngineError {
        return error.code
    } catch {
        return ZPFM_ERR_INTERNAL
    }
}

/// What upstream's file manager shows for an archive's level that did not
/// open (zpf_open_errors_text): of folder, or of the context's last open that
/// failed as an archive. Empty when there is nothing to show.
func openErrorsText(_ context: OpaquePointer, _ folder: OpaquePointer?) -> String {
    let lookup = NativeTextLookup()
    return withExtendedLifetime(lookup) {
        let size = zpf_open_errors_text(context, folder, NativeTextLookup.callback, lookup.user, nil, 0)
        guard size > 1 else { return "" }
        let text = try? withEngineStorage(size, of: CChar.self) { buffer -> String in
            zpf_open_errors_text(context, folder, NativeTextLookup.callback, lookup.user, buffer, size)
                == size
                ? String(cString: buffer) : ""
        }
        return text ?? resultText(ZPFM_ERR_NO_MEM)
    }
}

// Deliberately not Sendable. Use a context and all its folders on one serial
// executor; the C context owns mutable scratch. No implicit background work.
public final class Engine {
    fileprivate let handle: OpaquePointer
    public static var abiVersion: Int64 { zpfm_abi_version() }
    public static var capabilities: Int64 { zpfm_caps() }
    public static var placesAvailable: Bool {
        capabilities & ZPFM_CAP_PLACES != 0
    }
    public func places(_ kind: Int64) throws -> [String] {
        let check = { (code: Int64) in try EngineError.check(code, context: self.handle) }
        let total = try Property.read({ zpfm_places_get(handle, kind, -1, $0, $1, $2) }, check: check)
        guard case .signed(let count) = total, (0...100).contains(count) else {
            throw EngineError.contract(L("Invalid places count"))
        }
        var result: [String] = []
        // Places come from a file: invalid UTF-8 is refused, not repaired.
        let identity = { (value: ZpfmProp) throws -> Property in
            guard value.kind == ZPFM_KIND_STR, let ptr = value.v.str,
                let text = String(validatingCString: ptr)
            else {
                throw EngineError.contract(L("Invalid place identity"))
            }
            return .text(text)
        }
        for index in 0..<count {
            let place = try Property.read(
                { zpfm_places_get(handle, kind, index, $0, $1, $2) }, convert: identity, check: check)
            guard case .text(let text) = place else {
                throw EngineError.contract(L("Invalid place identity"))
            }
            result.append(text)
        }
        return result
    }
    public func savePlace(_ identity: String, slot: Int? = nil) throws {
        guard Self.placesAvailable else {
            throw EngineError.contract(L("Places unavailable or invalid identity"))
        }
        try EngineError.check(
            engineResult([identity]) {
                zpf_places_save(
                    handle, slot == nil ? ZPFM_PLACES_HISTORY : ZPFM_PLACES_BOOKMARKS,
                    slot.map(Int64.init) ?? -1,
                    $0[0])
            }, context: handle)
    }
    public func replaceHistory(_ paths: [String]) throws {
        try withEngineTexts(paths) { strings in
            let values = strings.map { text -> ZpfmProp in
                var value = ZpfmProp()
                value.kind = ZPFM_KIND_STR
                value.v.str = text
                return value
            }
            try EngineError.check(
                values.withUnsafeBufferPointer {
                    zpfm_history_replace(handle, $0.baseAddress, Int64($0.count))
                },
                context: handle)
        }
    }
    /// Folders History as the process keeps it, saved at Exit
    /// (zpf_places_history_save), as upstream's CApp::Save.
    public func saveHistory() throws {
        try EngineError.check(zpf_places_history_save(handle), context: handle)
    }

    public init(options: String = "") throws {
        guard Self.abiVersion == ZPFM_ABI_VERSION else {
            throw EngineError.contract(L("Unsupported engine ABI %1", String(describing: Self.abiVersion)))
        }
        var opened: OpaquePointer?
        let result = try withEngineText(options) { zpfm_open($0, &opened) }
        do { try EngineError.check(result, context: opened) } catch {
            // Unknown options can return an owned context even on failure.
            zpfm_close(opened)
            throw error
        }
        guard let opened else { throw EngineError.contract(L("Open returned no context")) }
        handle = opened
    }

    deinit { zpfm_close(handle) }

    public func property(_ id: Int64) throws -> Property {
        try Property.read({ zpfm_ctx_get_prop(handle, id, $0, $1, $2) }) {
            try EngineError.check($0, context: self.handle)
        }
    }

    public func openFolder(
        _ path: String, format: String = "", callbacks: UnsafePointer<ZpfmReadCallbacks>? = nil
    ) throws -> Folder {
        var opened: OpaquePointer?
        let result = try withEngineTexts([path, format]) { text in
            format.isEmpty
                ? zpfm_folder_open_with_callbacks(handle, text[0], callbacks, &opened)
                : zpf_open_format(handle, text[0], text[1], callbacks, &opened)
        }
        try EngineError.check(result, context: handle)
        guard let opened else { throw EngineError.contract(L("Open returned no folder")) }
        return Folder(engine: self, handle: opened)
    }
}

public final class Folder {
    fileprivate let engine: Engine  // Keeps the context alive until this folder closes.
    fileprivate let handle: OpaquePointer

    fileprivate init(engine: Engine, handle: OpaquePointer) {
        self.engine = engine
        self.handle = handle
    }

    deinit { _ = zpfm_folder_close(engine.handle, handle) }

    /// The level of this folder's archive that did not open, as upstream's
    /// panel shows it once it has opened the archive; empty when none.
    public var openErrors: String { openErrorsText(engine.handle, handle) }

    /// Why a folder opened with ZPF_NAVIGATION_REFRESH is empty (it can no
    /// longer be listed, or has gone); 0 when it was listed.
    public var unlisted: Int64 { zpf_navigation_unlisted(handle) }

    /// A seam, nil until a test sets it: the result a read of the folder's
    /// property fails with before the core is asked (ZPFM_OK asks it).
    nonisolated(unsafe) public static var propertyFailure: ((_ id: Int64) -> Int64)?
    public func property(_ id: Int64) throws -> Property {
        if let failure = Self.propertyFailure { try EngineError.check(failure(id)) }
        return try Property.read({ zpfm_folder_get_prop(handle, id, $0, $1, $2) }) {
            try EngineError.check($0, context: self.engine.handle)
        }
    }

    /// A seam, nil until a test sets it: the result an item's property read
    /// fails with before the core is asked (ZPFM_OK asks it).
    nonisolated(unsafe) public static var itemFailure: ((_ item: Int64, _ id: Int64) -> Int64)?
    /// Read in storage when one is given (TextStorage).
    public func itemProperty(_ item: Int64, _ id: Int64, in storage: TextStorage? = nil) throws -> Property {
        if let failure = Self.itemFailure { try EngineError.check(failure(item, id)) }
        return try Property.read({ zpfm_folder_get_item_prop(handle, item, id, $0, $1, $2) }, in: storage) {
            try EngineError.check($0, context: self.engine.handle)
        }
    }

    /// A seam, nil until a test sets it: the result the item count's read
    /// fails with before the core is asked.
    nonisolated(unsafe) public static var countFailure: Int64?
    /// How many items the folder lists: in Tree view those hidden in
    /// collapsed folders too, which no row shows.
    public func itemCount() throws -> Int64 {
        if let failure = Self.countFailure { try EngineError.check(failure) }
        var count: Int64 = 0
        try EngineError.check(zpfm_folder_get_num_items(handle, &count), context: engine.handle)
        return count
    }

    /// The items of the rows shown, in their order: in Tree view the shown
    /// ones, not those hidden in collapsed folders (zpf_display_rows).
    public func order() throws -> [Int64] {
        var count: Int64 = 0
        try EngineError.check(zpf_display_rows(handle, &count), context: engine.handle)
        guard count >= 0 else { throw EngineError.contract(L("Negative item count")) }
        return try (0..<count).map { position in
            var item: Int64 = -1
            try EngineError.check(zpfm_folder_get_order(handle, position, &item), context: engine.handle)
            return item
        }
    }

    public func resort(
        _ id: Int64, ascending: Int64 = ZPFM_SORT_DEFAULT,
        raw: Int64 = ZPFM_SORT_RAW_AUTO
    ) throws {
        try EngineError.check(zpfm_folder_resort(handle, id, ascending, raw), context: engine.handle)
    }
}

public struct MetadataColumn {
    public let id: Int64
    public let name: String
    public let sortable: Bool
    /// The provider names it (ZPF_META_NAMED): its name is shown as it is.
    public var named = false
}

public final class Metadata {
    /// A seam, nil until a test sets it: the result an item's value read
    /// fails with before the engine is asked (ZPFM_OK asks it).
    nonisolated(unsafe) public static var failure: ((_ item: Int64, _ id: Int64) -> Int64)?
    private let handle: OpaquePointer
    fileprivate init(folder: OpaquePointer) throws {
        var opened: OpaquePointer?
        try EngineError.check(zpf_metadata_open(folder, &opened))
        guard let opened else { throw EngineError.contract(L("No metadata handle")) }
        handle = opened
    }
    deinit { zpf_metadata_close(handle) }
    public func columns() throws -> [MetadataColumn] {
        let count = zpf_metadata_count(handle)
        guard count >= 0 else { throw EngineError.contract(L("Invalid column count")) }
        return try (0..<count).map { index in
            var column = ZpfMetadataColumn()
            try EngineError.check(zpf_metadata_column(handle, index, &column))
            return MetadataColumn(
                id: column.id, name: column.name.map { String(cString: $0) } ?? "",
                sortable: column.flags & ZPF_META_SORTABLE != 0, named: column.flags & ZPF_META_NAMED != 0)
        }
    }
    /// The value read into storage (ZPFM_TEXT_RESULT), retrying once at the
    /// reported capacity: its texts last until storage's next read.
    public func value(_ item: Int64, _ id: Int64, in storage: TextStorage) throws -> ZpfMetadataValue {
        if let failure = Self.failure { try EngineError.check(failure(item, id)) }
        var capacity = max(256, storage.capacity)
        for _ in 0..<2 {
            var value = ZpfMetadataValue()
            let buffer = try storage.reserve(capacity)
            let result = zpf_metadata_get(handle, item, id, &value, buffer, capacity)
            if result > 0 {
                capacity = result
                continue
            }
            try EngineError.check(result)
            return value
        }
        try EngineError.check(ZPFM_ERR_INTERNAL)  // the value cannot grow between two reads
        return ZpfMetadataValue()
    }
}

/// A panel's view (zpfm_view.h): the columns and sort of the folder type it
/// shows, remembered in that type's record and shared by both panes through
/// the store. A pane takes the view opened for a folder with the folder.
public final class PanelView {
    fileprivate let handle: OpaquePointer
    private init(_ handle: OpaquePointer) { self.handle = handle }
    deinit { zpf_view_free(handle) }
    /// A seam, nil until a test sets it: the result the open fails with
    /// before the core is asked (ZPFM_OK asks it).
    nonisolated(unsafe) public static var openFailure: (() -> Int64)?
    /// The view for folder, about to be shown in a pane whose view is
    /// current (nil for its first folder); folder is sorted by it. Its
    /// ZPFM_ERR_NO_MEM is the sort's, sized by the folder's items: thrown,
    /// as any other failure (the core ends 7zpfm for its small reads).
    public static func open(_ current: PanelView?, _ folder: Folder) throws -> PanelView {
        if let failure = openFailure { try EngineError.check(failure()) }
        var opened: OpaquePointer?
        try EngineError.check(zpf_view_open(current?.handle, folder.handle, &opened))
        guard let opened else { throw EngineError.contract(L("No view handle")) }
        return PanelView(opened)
    }
    /// A seam, nil until a test sets it: the result the columns' read fails
    /// with before the core is asked (ZPFM_OK asks it).
    nonisolated(unsafe) public static var columnsFailure: (() -> Int64)?
    /// The shown columns in their order, then the hidden ones.
    public func columns() throws -> [ZpfViewColumn] {
        if let failure = Self.columnsFailure { try EngineError.check(failure()) }
        var count: Int64 = 0
        try EngineError.check(zpf_view_columns(handle, nil, 0, &count))
        var columns = [ZpfViewColumn](repeating: ZpfViewColumn(), count: Int(count))
        try EngineError.check(zpf_view_columns(handle, &columns, count, &count))
        return Array(columns.prefix(Int(count)))
    }
    /// A seam, nil until a test sets it: the save's result in place of the
    /// store's, once a change is made.
    nonisolated(unsafe) public static var saveFailure: (() -> Int64)?
    /// A change's save: out of memory ends 7zpfm at the fatal exit
    /// (outOfMemoryExit), the record being a small display setting saved
    /// outside any operation; any other failure is returned, the change kept.
    private static func kept(_ saved: Int64) -> Int64 {
        let saved = saveFailure?() ?? saved
        if saved == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        return saved
    }
    /// Each change returns the store's failure, if any: the change holds.
    public func toggle(_ folder: Folder, _ id: Int64) throws -> Int64 {
        var saved = ZPFM_OK
        try EngineError.check(zpf_view_toggle(handle, folder.handle, id, &saved))
        return Self.kept(saved)
    }
    public func arrange(_ shown: [ZpfViewColumn]) throws -> Int64 {
        var saved = ZPFM_OK
        try EngineError.check(zpf_view_arrange(handle, shown, Int64(shown.count), &saved))
        return Self.kept(saved)
    }
    public func sort(_ folder: Folder, _ id: Int64, ascending: Int64 = ZPFM_SORT_DEFAULT) throws -> Int64 {
        var saved = ZPFM_OK
        try EngineError.check(zpf_view_sort(handle, folder.handle, id, ascending, &saved))
        return Self.kept(saved)
    }
    public var sortState: (id: Int64, ascending: Int64) {
        var id = ZPF_META_Name, ascending = ZPFM_SORT_ASC
        _ = zpf_view_sort_state(handle, &id, &ascending)
        return (id, ascending)
    }
}

extension Folder {
    /// View (F3) on disk: the totals of each folder among the operated items
    /// (zpf_metadata_scan_operated): the result, how many were counted, and
    /// the first folder that could not be (-1 for none).
    public func calculateOperatedTotals(callbacks: UnsafePointer<ZpfmReadCallbacks>?) -> (
        result: Int64, counted: Int64, failed: Int64
    ) {
        var counted: Int64 = 0, failed: Int64 = -1
        let result = zpf_metadata_scan_operated(handle, callbacks, &counted, &failed)
        return (result, counted, failed)
    }
    public func metadata() throws -> Metadata { try Metadata(folder: handle) }
    public func sortMetadata(_ id: Int64, ascending: Int64) throws {
        try EngineError.check(zpf_metadata_resort(handle, id, ascending), context: engine.handle)
    }
    public func select(_ op: Int64, _ argument: Int64 = 0) throws {
        try EngineError.check(zpfm_folder_sel_apply(handle, op, argument), context: engine.handle)
    }
    /// Select All, Deselect All and Invert Selection: in alternative selection
    /// mode the marks alone (zpf_display_marks).
    public func marks(_ op: Int64, _ argument: Int64, alternative: Bool) throws {
        try EngineError.check(
            zpf_display_marks(handle, op, argument, alternative ? 1 : 0), context: engine.handle)
    }
    public func selectType(select: Bool, alternative: Bool) throws {
        try EngineError.check(
            zpf_selection_type_apply(handle, select ? 1 : 0, alternative ? 1 : 0), context: engine.handle)
    }
    /// Select... and Deselect... by mask: in alternative selection mode the
    /// marks alone (zpf_display_mask).
    public func selectMask(_ mask: String, select: Bool, alternative: Bool) throws {
        try EngineError.check(
            try withEngineText(mask) { zpf_display_mask(handle, $0, select ? 1 : 0, alternative ? 1 : 0) },
            context: engine.handle)
    }
    /// A seam, nil until a test sets it: the result a read of this folder's
    /// selection (selection, selectionCount) fails with before the core is
    /// asked (ZPFM_OK asks it).
    nonisolated(unsafe) public static var selectionFailure: ((_ folder: Folder) -> Int64)?
    /// A seam, nil until a test sets it: the result a focus read fails with
    /// before the core is asked.
    nonisolated(unsafe) public static var focusFailure: Int64?
    /// How many items the selection holds, nothing copied: what a menu asks
    /// to offer a command, whatever the count.
    public func selectionCount(_ kind: Int64) throws -> Int64 {
        if let failure = Self.selectionFailure { try EngineError.check(failure(self)) }
        var count: Int64 = 0
        try EngineError.check(zpf_display_selection(handle, kind, nil, 0, &count), context: engine.handle)
        return count
    }
    /// The whole selection, copied at once: archives control the item count.
    public func selection(_ kind: Int64) throws -> Set<Int64> {
        let count = try selectionCount(kind)
        guard count > 0 else { return [] }
        return try withEngineStorage(count, of: Int64.self) { items in
            var copied: Int64 = 0
            try EngineError.check(
                zpf_display_selection(handle, kind, items, count, &copied), context: engine.handle)
            guard copied == count else {
                throw EngineError.contract(L("Selection changed while it was read"))
            }
            return Set(UnsafeBufferPointer(start: items, count: Int(count)))
        }
    }
    public func moveFocusOnly(_ item: Int64) throws {
        try EngineError.check(zpf_display_focus(handle, item), context: engine.handle)
    }
    public func focus() throws -> Int64 {
        if let failure = Self.focusFailure { try EngineError.check(failure) }
        var item: Int64 = -1
        try EngineError.check(zpfm_folder_sel_focus(handle, &item), context: engine.handle)
        return item
    }
    /// The Copy dialog's information about these items of the listing, in
    /// the core's words (zpf_transfer_info_text); shown is the pane's folder
    /// as the pane shows it. Out of memory throws.
    public func transferInfo(_ items: [Int64], shown: String) throws -> String {
        guard !items.isEmpty, isEngineText(shown) else { return "" }
        let worded = try items.withUnsafeBufferPointer { list in
            try withEngineText(shown) { folder in
                coreTextResult {
                    zpf_transfer_info_text(
                        handle, list.baseAddress, Int64(list.count), folder, $0, $1, $2, $3)
                }
            }
        }
        if worded.result == ZPFM_ERR_NO_MEM { throw EngineError(code: worded.result) }
        return worded.text
    }
    /// A seam, nil until a test sets it: the result the status read fails
    /// with before the core is asked.
    nonisolated(unsafe) public static var statusFailure: Int64?
    /// What the status bar shows, as upstream's Refresh_StatusBar (zpf_display_status).
    public func displayStatus() throws -> ZpfDisplayStatus {
        if let failure = Self.statusFailure { try EngineError.check(failure) }
        var status = ZpfDisplayStatus()
        status.struct_size = Int64(MemoryLayout<ZpfDisplayStatus>.size)
        try EngineError.check(zpf_display_status(handle, &status), context: engine.handle)
        return status
    }
}

/// A dialog's path history, as upstream's Copy, Add and Extract dialogs keep
/// it (zpfm_places.h): the entries it lists, newest first, and what its OK
/// saves. A history that cannot be read lists nothing; one that cannot be
/// saved stops nothing, as upstream ignores its saves, except out of memory,
/// which throws.
public final class PathHistory {
    private let handle: OpaquePointer
    public let entries: [String]
    /// ZPF_HISTORY_COPY, _ARCHIVE or _EXTRACT; out of memory throws.
    public init(_ which: Int64) throws {
        var opened: OpaquePointer?
        let result = zpf_history_load(zpfm_settings_get, which, &opened)
        guard result == ZPFM_OK, let opened else {
            throw EngineError(code: result == ZPFM_OK ? ZPFM_ERR_INTERNAL : result)
        }
        handle = opened
        entries = (0..<zpf_history_count(opened)).map { String(cString: zpf_history_entry(opened, $0)!) }
    }
    deinit { zpf_history_free(handle) }
    private static func saved(_ result: Int64) throws {
        if result == ZPFM_ERR_NO_MEM { throw EngineError(code: result) }
    }
    /// The destination read (zpf_transfer_target: the text typed, the number
    /// of items, its kind and path) once its folders are made.
    public func saveCopy(text: String, count: Int, kind: Int64, path: String) throws {
        guard isEngineText(text), isEngineText(path) else { return }
        try Self.saved(
            try withEngineTexts([text, path]) { fields in
                var target = ZpfTransferTarget(
                    struct_size: Int64(MemoryLayout<ZpfTransferTarget>.size), text: fields[0], source: nil,
                    other: nil,
                    items: nil, count: Int64(count), filesystem: 0)
                return zpf_history_save_copy(zpfm_settings_set, handle, &target, kind, fields[1])
            })
    }
    /// The archive's name as typed, against its folder, once OK's checks passed.
    public func saveArchive(folder: String, name: String) throws {
        guard isEngineText(folder), isEngineText(name) else { return }
        try Self.saved(
            try withEngineTexts([folder, name]) {
                zpf_history_save_archive(zpfm_settings_set, handle, $0[0], $0[1])
            })
    }
    /// The folder typed or picked (picked: the index of the entry chosen
    /// last, which the core takes while the text is that entry) and the
    /// separate folder's name (nil when there is none), at OK.
    public func saveExtract(directory: String, name: String?, picked: Int) throws {
        guard isEngineText(directory), name.map(isEngineText) != false else { return }
        try Self.saved(
            try withEngineTexts([directory, name]) {
                zpf_history_save_extract(zpfm_settings_set, handle, $0[0], $0[1], Int64(picked))
            })
    }
}

public struct PropertyRow: Equatable {
    public let name: String
    public let value: String
    // Semantic routing must never depend on a translated caption.
    public let sourceName: String
    public init(name: String, value: String, sourceName: String? = nil) {
        self.name = name
        self.value = value
        self.sourceName = sourceName ?? name
    }
}

extension Folder {
    /// Copy the independently owned snapshot before releasing its C storage.
    public func properties() throws -> [PropertyRow] {
        var original: OpaquePointer?
        try EngineError.check(zpfm_properties_open(handle, &original), context: engine.handle)
        guard let original else { throw EngineError.contract(L("No Properties source snapshot")) }
        defer { zpfm_properties_close(original) }
        var snapshot: OpaquePointer?
        let lookup = NativeTextLookup()
        defer { withExtendedLifetime(lookup) {} }
        try EngineError.check(
            zpf_properties_open_text(handle, NativeTextLookup.callback, lookup.user, &snapshot),
            context: engine.handle)
        guard let snapshot else { throw EngineError.contract(L("No Properties snapshot")) }
        defer { zpfm_properties_close(snapshot) }
        let count = zpfm_properties_count(snapshot)
        guard count >= 0, count == zpfm_properties_count(original) else {
            throw EngineError.contract(L("Invalid Properties count"))
        }
        return try (0..<count).map { index in
            var row = ZpfmPropertyRow()
            try EngineError.check(zpfm_properties_get(snapshot, index, &row))
            guard let name = row.name, let value = row.value else {
                throw EngineError.contract(L("Invalid Properties row"))
            }
            var source = ZpfmPropertyRow()
            try EngineError.check(zpfm_properties_get(original, index, &source))
            guard let sourceName = source.name else {
                throw EngineError.contract(L("Invalid Properties source"))
            }
            return PropertyRow(
                name: String(cString: name), value: String(cString: value),
                sourceName: String(cString: sourceName))
        }
    }
}

/// An entry of the 7-Zip submenu (zpf_sevenzip_menu).
public struct SevenZipEntry: Sendable {
    public let command: Int64
    public let level: Int64
    public let argument: String
    public let label: String
    /// After the 7-Zip submenu, in the menu that holds it (CRC SHA unless the
    /// 7-Zip page asks for it inside).
    public let outside: Bool
}

/// The 7-Zip page's values (zpf_context_menu_options), upstream's defaults
/// for a value or a store that cannot be read, as its menu reads them. Out of
/// memory, a setting's read outside any operation, ends 7zpfm at the fatal
/// exit (outOfMemoryExit).
public struct ContextMenuPage: Sendable, Equatable {
    public var cascaded = true
    public var icons = false
    public var elimDup = true
    public var flags: Int64 = 0xFFFF_FFFF
    public init() {}
    /// A seam, nil until a test sets it: the result the read fails with
    /// once the core has given its values.
    nonisolated(unsafe) public static var loadFailure: Int64?
    public static func load() -> ContextMenuPage {
        var options = ZpfContextMenuOptions()
        var failed: UnsafePointer<CChar>?
        let read = zpf_context_menu_options(zpfm_settings_get, &options, &failed)
        if (loadFailure ?? read) == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        var page = ContextMenuPage()
        page.cascaded = options.cascaded != 0
        page.icons = options.icons != 0
        page.elimDup = options.elim_dup != 0
        page.flags = options.flags
        return page
    }
}

extension Folder {
    /// A seam, nil until a test sets it: the result a gate fails with before
    /// the core is asked.
    nonisolated(unsafe) public static var gateFailure: Int64?
    /// Whether a command can run here, and why not, as the core decides it
    /// for every frontend (zpf_command_gate): reason 0, or zpfm_command_state's
    /// reason, with an archive's own reason as detail. Nothing is opened. A
    /// gate that could not be read (out of memory) is no refusal: result is
    /// its failure, the reason 2 only so that nothing is offered.
    public func gate(_ symbol: String, flags: Int64 = 0) -> (result: Int64, reason: Int64, detail: Int64) {
        guard Engine.capabilities & ZPFM_CAP_COMMANDS != 0 else { return (ZPFM_OK, 2, 0) }
        var reason: Int64 = 2, detail: Int64 = 0
        let result =
            Folder.gateFailure
            ?? engineResult([symbol]) {
                zpf_command_gate($0[0], handle, flags | ZPFM_CMD_WIRED, &reason, &detail)
            }
        return result == ZPFM_OK ? (result, reason, detail) : (result, 2, 0)
    }
    /// The same for several commands at once, as a toolbar asks them: the
    /// folder and the archive's state are read once (zpf_command_gates). Each
    /// answer has the call's result for that command, which says why when
    /// the state cannot be read.
    public func gates(_ symbols: [String]) -> [String: (result: Int64, reason: Int64, detail: Int64)] {
        guard Engine.capabilities & ZPFM_CAP_COMMANDS != 0 else {
            return Dictionary(
                uniqueKeysWithValues: symbols.map { ($0, (Int64(ZPFM_OK), Int64(2), Int64(0))) })
        }
        let count = symbols.count
        var results = [Int64](repeating: ZPFM_ERR_INVALID_ARG, count: count)
        var reasons = [Int64](repeating: 2, count: count)
        var details = [Int64](repeating: 0, count: count)
        let flags = [Int64](repeating: ZPFM_CMD_WIRED, count: count)
        let all = engineResult(symbols) { pointers in
            pointers.withUnsafeBufferPointer {
                zpf_command_gates(handle, Int64(count), $0.baseAddress, flags, &results, &reasons, &details)
            }
        }
        var answers: [String: (result: Int64, reason: Int64, detail: Int64)] = [:]
        for (index, symbol) in symbols.enumerated() {
            answers[symbol] = (all == ZPFM_OK ? results[index] : all, reasons[index], details[index])
        }
        return answers
    }
    public func commandEnabled(_ symbol: String, flags: Int64 = 0) -> Bool {
        gate(symbol, flags: flags).reason == 0
    }
    /// Why a command is unavailable, in the core's words.
    public static func gateText(_ gate: (reason: Int64, detail: Int64)) -> String {
        let lookup = NativeTextLookup()
        let length = zpf_command_gate_text(
            gate.reason, gate.detail, NativeTextLookup.callback, lookup.user, nil, 0)
        guard length > 1 else { return "" }
        let text = try? withEngineStorage(length, of: CChar.self) { buffer -> String in
            zpf_command_gate_text(
                gate.reason, gate.detail, NativeTextLookup.callback, lookup.user, buffer, length)
                == length ? String(cString: buffer) : ""
        }
        return text ?? resultText(ZPFM_ERR_NO_MEM)
    }
    /// Seams, nil until a test sets them: the result the 7-Zip submenu's
    /// composition, or a context source's capture, fails with before the
    /// core is asked.
    nonisolated(unsafe) public static var sevenZipMenuFailure: Int64?
    nonisolated(unsafe) public static var contextSourceFailure: Int64?
    /// The 7-Zip submenu for the operated items, as the core composes it
    /// (zpf_sevenzip_menu) for the 7-Zip page's values, Shift held or not
    /// (upstream's extended verbs); with no entries, the call's failure, if
    /// it failed.
    public func sevenZipMenu(_ page: ContextMenuPage = ContextMenuPage(), extended: Bool = false) -> (
        entries: [SevenZipEntry], result: Int64
    ) {
        let lookup = NativeTextLookup()
        var menu: OpaquePointer?, reason: Int64 = 0
        let mode = (page.cascaded ? ZPF_SEVENZIP_CASCADED : 0) | (extended ? ZPF_SEVENZIP_EXTENDED : 0)
        let result =
            Folder.sevenZipMenuFailure
            ?? zpf_sevenzip_menu(
                handle, page.flags, mode, NativeTextLookup.callback, lookup.user, &menu, &reason)
        guard result == ZPFM_OK, let menu else { return ([], result == ZPFM_OK ? ZPFM_ERR_NO_MEM : result) }
        defer { zpf_sevenzip_menu_free(menu) }
        var entries: [SevenZipEntry] = []
        for index in 0..<max(0, zpf_sevenzip_menu_count(menu)) {
            var entry = ZpfSevenZipEntry()
            guard zpf_sevenzip_menu_entry(menu, index, &entry) == ZPFM_OK else { continue }
            entries.append(
                SevenZipEntry(
                    command: entry.command, level: entry.level,
                    argument: entry.argument.map { String(cString: $0) } ?? "",
                    label: entry.label.map { String(cString: $0) } ?? "", outside: entry.outside != 0))
        }
        return (entries, ZPFM_OK)
    }
    /// What a context menu opening now is for (zpf_context_source): this
    /// folder and its operated items.
    public func contextSource() throws -> ContextSource {
        var made: OpaquePointer?
        try EngineError.check(Folder.contextSourceFailure ?? zpf_context_source(handle, nil, 0, &made))
        guard let made else {
            throw EngineError(code: ZPFM_ERR_INTERNAL, description: resultText(ZPFM_ERR_INTERNAL))
        }
        return ContextSource(handle: made, folder: self)
    }
}

/// What a context menu's entry is for (zpf_context_source), which keeps its
/// folder while it lives.
public final class ContextSource {
    private let handle: OpaquePointer
    public let folder: Folder
    fileprivate init(handle: OpaquePointer, folder: Folder) {
        self.handle = handle
        self.folder = folder
    }
    deinit { zpf_context_source_free(handle) }
    /// Whether an entry may run in now, the folder its pane shows: ZPFM_OK,
    /// or ZPFM_ERR_CHANGED when the folder, its operated items or its archive
    /// changed (zpf_context_source_check), worded by zpf_context_source_text.
    public func check(_ now: Folder?) -> Int64 { zpf_context_source_check(handle, now?.handle) }
}

/// Immutable C identity copied from the original open, independent of context and
/// folder lifetime. Operations reopen private contexts; they never mutate this
/// identity. Successful mutations make it stale. ARC keeps it alive through
/// synchronous worker callbacks.
public final class ArchiveReadIdentity: @unchecked Sendable {
    public func text(_ field: Int64) throws -> String {
        var value: UnsafePointer<CChar>?
        try EngineError.check(zpf_operation_identity_get(handle, field, &value))
        guard let value else { throw EngineError.contract(L("Missing archive identity field")) }
        return String(cString: value)
    }
    private let handle: OpaquePointer
    fileprivate init(owned handle: OpaquePointer) { self.handle = handle }
    /// The C identity, for a synchronous call of an internal C extension that
    /// takes it (launch/zpfm_external.h). It stays owned here.
    public func withHandle<T>(_ body: (OpaquePointer) throws -> T) rethrows -> T { try body(handle) }
    public func directory(_ path: String, callbacks: UnsafePointer<ZpfmReadCallbacks>? = nil) throws
        -> ArchiveReadIdentity
    {
        guard isEngineText(path) else { throw EngineError(code: ZPFM_ERR_TEXT_NUL) }
        let engine = try Engine()
        var folder: OpaquePointer?
        try EngineError.check(
            try withEngineText(path) {
                zpf_operation_identity_view(handle, engine.handle, $0, 0, callbacks, &folder)
            })
        guard let folder else { throw EngineError.contract(L("No archive directory")) }
        defer { _ = zpfm_folder_close(engine.handle, folder) }
        return try ArchiveReadIdentity(folder: folder)
    }
    public func enter(
        _ member: String, format: String = "", callbacks: UnsafePointer<ZpfmReadCallbacks>? = nil
    ) throws -> ArchiveReadIdentity {
        guard !member.isEmpty else {
            throw EngineError(code: ZPFM_ERR_INVALID_ARG, description: L("Invalid archive member"))
        }
        var captured: OpaquePointer?
        try EngineError.check(
            try withEngineTexts([member, format]) {
                zpf_operation_read_enter(handle, $0[0], $0[1], callbacks, &captured)
            })
        guard let captured else { throw EngineError.contract(L("No nested archive identity")) }
        return ArchiveReadIdentity(owned: captured)
    }
    fileprivate init(folder: OpaquePointer) throws {
        guard Self.available || Self.extractAvailable else {
            throw EngineError.contract(L("Retained archive reads unavailable"))
        }
        var opened: OpaquePointer?
        try EngineError.check(zpf_operation_identity_capture(folder, &opened))
        guard let opened else { throw EngineError.contract(L("No archive identity")) }
        handle = opened
    }
    deinit { zpf_operation_identity_free(handle) }
    /// A seam, nil until a test sets it: the result the check fails with
    /// before the core is asked.
    nonisolated(unsafe) public static var checkFailure: Int64?
    /// Metadata validation only; workers must still recheck around callbacks.
    /// False where the source changed (ZPFM_ERR_CHANGED), an answer; a check
    /// that fails otherwise is thrown, never "changed".
    public var isCurrent: Bool {
        get throws {
            let checked = Self.checkFailure ?? zpf_operation_identity_check(handle)
            guard checked != ZPFM_ERR_CHANGED else { return false }
            try EngineError.check(checked)
            return true
        }
    }
    /// This level at its root, as its copy now is (earlier identities of a
    /// changed level are stale).
    public func current() throws -> ArchiveReadIdentity {
        var captured: OpaquePointer?
        try EngineError.check(zpf_operation_identity_current(handle, &captured))
        guard let captured else { throw EngineError.contract(L("No archive identity")) }
        return ArchiveReadIdentity(owned: captured)
    }
    /// Writes this level's copy into its parent (the outer file, or the
    /// parent level's copy). Use a current identity.
    public func updateParent(callbacks: UnsafePointer<ZpfmUpdateCallbacks>?) -> Int64 {
        zpf_operation_mutation_update_parent(handle, callbacks)
    }
    /// Keeps this level's copy in folder, a recovery item of the scratch
    /// store (zpf_operation_identity_keep_in): its result, and the copy's new
    /// path. Onto another filesystem the whole archive is copied, with
    /// callbacks' progress and cancel: call it on a worker.
    public func keep(in folder: String, callbacks: UnsafePointer<ZpfmReadCallbacks>?) -> (Int64, String?) {
        do {
            return try withEngineText(folder) { folder -> (Int64, String?) in
                let size = zpf_operation_identity_keep_in(handle, folder, nil, 0, nil)
                guard size > 0 else { return (size < 0 ? size : ZPFM_ERR_INTERNAL, nil) }
                return try withEngineStorage(size, of: CChar.self) { path in
                    let kept = zpf_operation_identity_keep_in(handle, folder, path, size, callbacks)
                    return (kept, kept == ZPFM_OK ? String(cString: path) : nil)
                }
            }
        } catch {
            return ((error as? EngineError)?.code ?? ZPFM_ERR_NO_MEM, nil)
        }
    }
    /// A panel showing this nested level holds it: a change inside it then waits
    /// for the level to be left. A change to a level nobody holds is written up
    /// through its parents at once.
    @discardableResult public func hold() -> Bool { zpf_operation_identity_hold(handle) == ZPFM_OK }
    /// Ends a hold; discard (the user declined the update) refuses later changes.
    public func release(discard: Bool) { _ = zpf_operation_identity_release(handle, discard ? 1 : 0) }
    public func sameLevel(_ other: ArchiveReadIdentity) -> Bool {
        zpf_operation_identity_same_level(handle, other.handle) == ZPFM_TRUE
    }
    /// The level holding this nested level's member, or nil.
    public func parent() -> ArchiveReadIdentity? {
        var captured: OpaquePointer?
        guard zpf_operation_identity_parent(handle, &captured) == ZPFM_OK, let captured else { return nil }
        return ArchiveReadIdentity(owned: captured)
    }
    public static var available: Bool { true }
    public static var copyAvailable: Bool {
        available
    }
    public static var extractAvailable: Bool { true }
    /// nil means the entire retained view; an empty explicit selection is refused.
    /// Names must be NAME values from that view (relative paths only for Flat).
    /// Destination must already exist, unless into: then it is made first, as
    /// an extraction's folder is (zpf_operation_read_extract_into), with leaf, a
    /// folder name the operation derived, beneath it. Options/callbacks are
    /// borrowed synchronously; the core reopens the exact retained source and
    /// checks destination confinement. A scratch copy (one handed to another
    /// program, which the archive can make again) is not flushed to disk; any
    /// other is, before success is returned.
    public func extract(
        names: [String]?, destination: String,
        options: inout ZpfExtractOptions,
        callbacks: UnsafePointer<ZpfmUpdateCallbacks>?,
        scratch: Bool = false, into: Bool = false, leaf: String? = nil
    ) -> Int64 {
        guard Self.extractAvailable else { return ZPFM_ERR_NOT_SUPPORTED }
        guard destination.hasPrefix("/") else { return ZPFM_ERR_INVALID_ARG }
        if let names, names.isEmpty || names.contains(where: { $0.isEmpty }) {
            return ZPFM_ERR_INVALID_ARG
        }
        return engineResult([destination, leaf] + (names ?? [])) { texts in
            let target = texts[0], folder = texts[1]
            let items = Array(texts.dropFirst(2))
            return items.withUnsafeBufferPointer { list in
                let given = names == nil ? nil : list.baseAddress, count = Int64(list.count)
                guard into else {
                    let extract = scratch ? zpf_operation_read_extract_scratch : zpf_operation_read_extract
                    return extract(handle, given, count, target, &options, callbacks)
                }
                return zpf_operation_read_extract_into(
                    handle, given, count, target, folder, &options, callbacks)
            }
        }
    }
    /// An archive entered inside another archive (a private copy of its member).
    public var isNested: Bool { (try? text(ZPF_OPERATION_IDENTITY_MEMBER))?.isEmpty == false }
    /// Probe on the operation worker when passwords may be required. A retained
    /// view is never replaced by a newly opened display path after this check.
    public func probeAdd(callbacks: UnsafePointer<ZpfmReadCallbacks>?) -> Int64 {
        var caps: Int64 = 0, reason: Int64 = 0
        let result = zpf_operation_mutation_probe(handle, callbacks, &caps, &reason)
        return result == ZPFM_OK && caps & ZPF_OPERATION_MUTATION_ADD == 0 ? ZPFM_ERR_NOT_SUPPORTED : result
    }
    /// A Copy or Move once its dialog was read, as the core carries it out
    /// (zpf_transfer_run): source is the archive view the items are in, or nil
    /// with directory their folder, or nil with directory nil for absolute
    /// paths (files from another program); destination the archive view to
    /// copy into, else path by kind (ZPF_TARGET_*). Both endpoints are owned
    /// for the synchronous call. ownNames: out of an archive into a folder,
    /// each item under its own name (ZPFM_TRANSFER_OWN_NAMES).
    public static func run(
        source: ArchiveReadIdentity?, directory: String?, names: [String],
        destination: ArchiveReadIdentity?, path: String?, kind: Int64, move: Bool,
        callbacks: UnsafePointer<ZpfmUpdateCallbacks>?,
        ask: ZpfTransferAskFn? = nil, askUser: UnsafeMutableRawPointer? = nil, ownNames: Bool = false
    ) -> Int64 {
        guard copyAvailable else { return ZPFM_ERR_NOT_SUPPORTED }
        guard !names.isEmpty else { return ZPFM_ERR_INVALID_ARG }
        return withExtendedLifetime((source, destination)) {
            engineResult([directory, path] + names) { texts in
                let folder = texts[0], output = texts[1]
                return Array(texts.dropFirst(2)).withUnsafeBufferPointer { items in
                    var request = ZpfTransferRun(
                        struct_size: Int64(MemoryLayout<ZpfTransferRun>.size), source: source?.handle,
                        directory: folder, items: items.baseAddress, count: Int64(items.count),
                        destination: destination?.handle, path: output, kind: kind,
                        flags: (move ? ZPFM_TRANSFER_MOVE : 0) | (ownNames ? ZPFM_TRANSFER_OWN_NAMES : 0))
                    return zpf_transfer_run(&request, callbacks, ask, askUser)
                }
            }
        }
    }
    /// The question before a move out of this archive, in the core's words
    /// (zpf_transfer_move_out_text): part 0 its title, 1 its text.
    public func moveOutText(count: Int, part: Int64) -> String {
        coreText { zpf_transfer_move_out_text(handle, nil, 1, Int64(count), part, $0, $1, $2, $3) }
    }
    public func transfer(
        names: UnsafePointer<UnsafePointer<CChar>?>?, count: Int64,
        destination: String, move: Bool, replace: Bool,
        callbacks: UnsafePointer<ZpfmUpdateCallbacks>?
    ) -> Int64 {
        guard Self.copyAvailable, count > 0 else { return ZPFM_ERR_INVALID_ARG }
        return engineResult([destination]) {
            zpf_operation_mutation_transfer(
                handle, nil, nil, $0[0], names, count,
                (move ? ZPFM_TRANSFER_MOVE : 0) | (replace ? ZPFM_TRANSFER_REPLACE : 0), callbacks)
        }
    }
    public func copy(
        names: UnsafePointer<UnsafePointer<CChar>?>?, count: Int64,
        destination: String, replace: Bool, callbacks: UnsafePointer<ZpfmReadCallbacks>?
    ) -> Int64 {
        guard Self.copyAvailable, count > 0 else { return ZPFM_ERR_INVALID_ARG }
        var update = ZpfmUpdateCallbacks(
            struct_size: Int64(MemoryLayout<ZpfmUpdateCallbacks>.size),
            read: callbacks?.pointee
                ?? ZpfmReadCallbacks(
                    struct_size: Int64(MemoryLayout<ZpfmReadCallbacks>.size),
                    user: nil, progress: nil, password: nil), event: nil)
        return engineResult([destination]) {
            zpf_operation_mutation_transfer(
                handle, nil, nil, $0[0], names, count, replace ? ZPFM_TRANSFER_REPLACE : 0, &update)
        }
    }
    public func verify(
        names: UnsafePointer<UnsafePointer<CChar>?>?, count: Int64,
        method: String, callbacks: UnsafePointer<ZpfmUpdateCallbacks>?,
        user: UnsafeMutableRawPointer?, report: ZpfmReportFn?,
        progressUser: UnsafeMutableRawPointer? = nil, progress: ZpfArchiveProgressFn? = nil
    ) -> Int64 {
        guard count > 0 else { return ZPFM_ERR_INVALID_ARG }
        let lookup = NativeTextLookup()
        return engineResult([method]) {
            zpf_operation_read_verify_progress_text(
                handle, names, count, $0[0], callbacks, user, report,
                NativeTextLookup.callback, lookup.user, progressUser, progress)
        }
    }
}

extension Folder {
    /// A seam, nil until a test sets it: the result a capture of the
    /// folder's archive identity fails with before the core is asked.
    nonisolated(unsafe) public static var identityFailure: Int64?
    public func archiveReadIdentity() throws -> ArchiveReadIdentity {
        if let failure = Self.identityFailure { try EngineError.check(failure) }
        return try ArchiveReadIdentity(folder: handle)
    }
    /// archiveReadIdentity, or nil where the archive changed since it was
    /// opened (ZPFM_ERR_CHANGED), an answer: any other failure is thrown.
    public func unchangedArchiveIdentity() throws -> ArchiveReadIdentity? {
        do {
            return try archiveReadIdentity()
        } catch let error as EngineError where error.code == ZPFM_ERR_CHANGED {
            return nil
        }
    }
}

/// Immutable retained source/view. Mutation opens private contexts and invalidates
/// this snapshot after publication; callers must capture a newly opened folder.
public final class ArchiveMutationIdentity: @unchecked Sendable {
    private let handle: OpaquePointer
    /// What the view can change is the core's gate's to say (the pane asks
    /// it); nothing is opened here.
    fileprivate init(folder: OpaquePointer) throws {
        var captured: OpaquePointer?
        try EngineError.check(zpf_operation_identity_capture(folder, &captured))
        guard let captured else { throw EngineError.contract(L("No archive identity")) }
        handle = captured
    }
    deinit { zpf_operation_identity_free(handle) }
    public func delete(_ names: [String], callbacks: UnsafePointer<ZpfmUpdateCallbacks>?) -> Int64 {
        guard !names.isEmpty, names.allSatisfy({ !$0.isEmpty }) else { return ZPFM_ERR_INVALID_ARG }
        return engineResult(names) { pointers in
            pointers.withUnsafeBufferPointer {
                zpf_operation_mutation_delete(handle, $0.baseAddress, Int64($0.count), callbacks)
            }
        }
    }
    public func comment(_ name: String, callbacks: UnsafePointer<ZpfmReadCallbacks>?) throws -> String {
        try withEngineText(name) { name in
            let length = zpf_operation_comment_get(handle, name, nil, 0, callbacks)
            if length < 0 { try EngineError.check(length) }
            guard length <= 65535 else { throw EngineError(code: ZPFM_ERR_INTERNAL) }
            var bytes = [CChar](repeating: 0, count: Int(length) + 1)
            let read = zpf_operation_comment_get(handle, name, &bytes, Int64(bytes.count), callbacks)
            if read < 0 { try EngineError.check(read) }
            guard read == length,
                let value = String(bytes: bytes.map { UInt8(bitPattern: $0) }, encoding: .utf8)
            else {
                throw EngineError(code: ZPFM_ERR_INTERNAL)
            }
            return String(value.dropLast())  // API length excludes its terminating NUL.
        }
    }
    public func setComment(_ name: String, value: String, callbacks: UnsafePointer<ZpfmUpdateCallbacks>?)
        -> Int64
    {
        guard value.utf8.count <= 65535 else { return ZPFM_ERR_INVALID_ARG }
        return engineResult([name, value]) { zpf_operation_mutation_comment(handle, $0[0], $0[1], callbacks) }
    }
    public func createFolder(_ name: String, callbacks: UnsafePointer<ZpfmUpdateCallbacks>?) -> Int64 {
        engineResult([name]) { zpf_operation_mutation_create_folder(handle, $0[0], callbacks) }
    }
    public func rename(_ name: String, to value: String, callbacks: UnsafePointer<ZpfmUpdateCallbacks>?)
        -> Int64
    {
        engineResult([name, value]) { zpf_operation_mutation_rename(handle, $0[0], $0[1], callbacks) }
    }
}

extension Folder {
    public func archiveMutationIdentity() throws -> ArchiveMutationIdentity {
        try ArchiveMutationIdentity(folder: handle)
    }
}

/// The shared naming policy (zpfm_naming.h): whether an operation accepts a
/// name, by the ZPF_NAME_* rules for its purpose. A check that fails is
/// thrown with its result, apart from the reasons a name is refused: out of
/// memory (the check copies the name, which an archive may make any length)
/// refuses the request as out of memory, not as an invalid name.
public enum NameRules {
    /// A seam, nil until a test sets it: the result the check fails with
    /// before the core is asked.
    nonisolated(unsafe) public static var failure: Int64?
    public static func valid(_ name: String, _ rules: Int64) throws -> Bool {
        let reasons = failure ?? withEngineBytes(name) { zpf_name_check($0, $1, rules) }
        try EngineError.check(min(reasons, 0))
        return reasons == 0
    }
}

/// Shared archive and extraction folder names (zpfm_naming.h).
public enum Naming {
    /// Default archive name, without extension, for items of one folder
    /// (upstream CreateArchiveName on the real items).
    public static func archiveName(paths: [String], hash: Bool) -> String {
        let name = try? withEngineTexts(paths) { pointers in
            pointers.withUnsafeBufferPointer { buffer in
                text {
                    zpf_archive_default_name(buffer.baseAddress, Int64(buffer.count), hash ? 1 : 0, $0, $1)
                }
            }
        }
        return (name ?? nil) ?? "Archive"
    }
    /// Running out of memory while the core made a name.
    public struct OutOfMemory: Error {}
    /// The archive a typed Add to Archive name gives (upstream's
    /// GetFinalPath_Smart); nil for an incorrect archive path. Out of memory
    /// throws.
    public static func archiveFinalPath(directory: String?, name: String, extension: String) throws -> String?
    {
        guard isEngineText(name), directory.map(isEngineText) != false, isEngineText(`extension`) else {
            return nil
        }
        var result = ZPFM_OK
        let path: String?
        do {
            path = try withEngineTexts([directory, name, `extension`]) { texts in
                text(&result) { zpf_archive_final_path(texts[0], texts[1], texts[2], $0, $1) }
            }
        } catch {
            throw OutOfMemory()
        }
        if result == ZPFM_ERR_NO_MEM { throw OutOfMemory() }
        return path
    }
    /// Sizes, then fills a core text result; nil on a core error.
    private static func text(_ call: (UnsafeMutablePointer<CChar>?, Int64) -> Int64) -> String? {
        var result = ZPFM_OK
        return text(&result, call)
    }
    /// As text, with the core's result: its error, or ZPFM_ERR_NO_MEM when the
    /// text changed between the two calls.
    private static func text(
        _ result: inout Int64, _ call: (UnsafeMutablePointer<CChar>?, Int64) -> Int64
    ) -> String? {
        let length = call(nil, 0)
        guard length >= 0 else {
            result = length
            return nil
        }
        let text = try? withEngineStorage(length + 1, of: CChar.self) { buffer -> String? in
            call(buffer, length + 1) == length ? String(cString: buffer) : nil
        }
        guard let text else {
            result = ZPFM_ERR_NO_MEM
            return nil
        }
        return text
    }
}

/// Relative operation identities are byte strings, never Unicode-normalized or
/// resolved through directory links. Snapshots remain lexical, not inode leases.
public enum RelativeOperationPath {
    public static func valid(_ name: String) throws -> Bool {
        try NameRules.valid(name, ZPF_NAME_PATH | ZPF_NAME_NO_BACKSLASH)
    }
    /// The names an operation acts on when a folder and items below it are
    /// both selected: each name not below another (zpf_names_topmost), in order.
    public static func topmost(_ names: [String]) throws -> [String] {
        guard !names.isEmpty else { return [] }
        var kept = [Int64](repeating: 1, count: names.count)
        let result = try withEngineTexts(names) { pointers in
            zpf_names_topmost(pointers, Int64(names.count), &kept)
        }
        guard result >= 0 else { throw EngineError(code: result) }
        return names.indices.filter { kept[$0] != 0 }.map { names[$0] }
    }
    /// A seam, nil until a test sets it: the result and errno the second
    /// zpf_mutate_path_folder call fails with before the core is asked.
    nonisolated(unsafe) public static var fillFailure: (result: Int64, error: Int64)?
    /// The folder holding name below root, walked without following a link
    /// (zpf_mutate_path_folder): for an operation the system takes by path.
    /// Each call's failure is thrown with its reason, and a folder whose
    /// length changed between the two calls as ZPFM_ERR_CHANGED. A disk path,
    /// not archive data: out of memory ends 7zpfm at the fatal exit
    /// (outOfMemoryExit).
    public static func containing(root: String, name: String) throws -> (directory: String, leaf: String) {
        var error: Int64 = 0
        func failure(_ result: Int64, _ error: Int64) -> EngineError {
            if result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
            return EngineError(code: result, description: MutatePath.reason(result, error))
        }
        let folder = try exitingOnOutOfMemory {
            try withEngineTexts([root, name]) { texts in
                let length = zpf_mutate_path_folder(texts[0], texts[1], nil, 0, &error)
                guard length >= 0 else { throw failure(length, error) }
                return try withEngineStorage(length + 1, of: CChar.self) { buffer -> String in
                    // The folders are walked again: a descriptor limit or a
                    // rename meanwhile fails this call alone.
                    let filled: Int64
                    if let fillFailure {
                        filled = fillFailure.result
                        error = fillFailure.error
                    } else {
                        filled = zpf_mutate_path_folder(texts[0], texts[1], buffer, length + 1, &error)
                    }
                    guard filled == length else {
                        throw filled < 0 ? failure(filled, error) : failure(ZPFM_ERR_CHANGED, 0)
                    }
                    return String(cString: buffer)
                }
            }
        }
        return (folder, String(name.split(separator: "/", omittingEmptySubsequences: false).last ?? ""))
    }
}

/// Rename, Create Folder, Create File and permanent Delete below a panel's
/// folder, never through a link (zpf_mutate_path), and their failures in
/// upstream's words.
public enum MutatePath {
    /// ZPFM_OK or the result, with the system's errno in error.
    public static func run(
        root: String, operation: Int64, name: String, newName: String? = nil, error: inout Int64
    ) -> Int64 {
        var system: Int64 = 0
        let result = engineResult([root, name, newName]) {
            zpf_mutate_path($0[0], operation, $0[1], $0[2], &system)
        }
        error = system
        return result
    }
    /// An item moved to another path on its filesystem, never replacing what
    /// is there, its new name as it is spelled (zpf_mutate_move): ZPFM_OK or
    /// the result, with the system's errno in error.
    public static func move(from: String, to: String, error: inout Int64) -> Int64 {
        var system: Int64 = 0
        let result = engineResult([from, to]) { zpf_mutate_move($0[0], $0[1], &system) }
        error = system
        return result
    }
    /// A file's comment on disk set in its folder's descript.ion
    /// (zpf_mutate_comment_set): ZPFM_OK or the result, with the system's
    /// errno in error.
    public static func setComment(root: String, name: String, value: String, error: inout Int64) -> Int64 {
        var system: Int64 = 0
        let result = engineResult([root, name, value]) {
            zpf_mutate_comment_set($0[0], $0[1], $0[2], &system)
        }
        error = system
        return result
    }
    /// A failure's title and message: upstream's title, the item and the reason.
    public static func failure(operation: Int64, name: String, result: Int64, error: Int64) -> (
        String, String
    ) {
        // A name that cannot reach C whole is not named: the reason says why.
        let named = isEngineText(name) ? name : ""
        let words = { (part: Int64) in
            engineWords(named) { name in
                coreText { zpf_mutate_failure_text(operation, name, result, error, part, $0, $1, $2, $3) }
            }
        }
        return (words(0), words(1))
    }
    /// The reason alone.
    public static func reason(_ result: Int64, _ error: Int64) -> String {
        engineWords("") { none in
            coreText { zpf_mutate_failure_text(ZPFM_MUTATE_RENAME, none, result, error, 1, $0, $1, $2, $3) }
        }
    }
}

/// What a pane keeps when it lists a folder again, as upstream's
/// SaveSelectedState and RefreshListCtrl (zpfm_display.h).
public final class DisplayState {
    fileprivate let handle: OpaquePointer
    fileprivate init(_ handle: OpaquePointer) { self.handle = handle }
    deinit { zpf_display_state_free(handle) }
    /// The state Up leaves, as upstream's OpenParentFolder: the item named
    /// focus focused and selected (marked unless alternative). A state that
    /// cannot be made (out of memory: it holds the name) is thrown.
    public static func named(_ focus: String, alternative: Bool) throws -> DisplayState {
        var state: OpaquePointer?
        try EngineError.check(
            try withEngineTexts([focus]) { zpf_display_named($0[0], alternative ? 1 : 0, &state) })
        guard let state else { throw EngineError.contract(L("No display state")) }
        return DisplayState(state)
    }
    /// After a change made in the pane: focus focused and selected, marked
    /// unless alternative (upstream's alternative selection mode); clear drops
    /// the marks (zpf_display_change). A change that fails (out of memory)
    /// is thrown: the marks may be cleared already, so the state is not used.
    public func change(focus: String?, clear: Bool, alternative: Bool) throws {
        let flags = (clear ? Int64(1) : 0, alternative ? Int64(1) : 0)
        // A focus that cannot reach C whole focuses nothing.
        let named = focus.flatMap { isEngineText($0) ? $0 : nil }
        try EngineError.check(
            try withEngineTexts([named]) { zpf_display_change(handle, $0[0], flags.0, flags.1) })
    }
}

extension Folder {
    /// The marks and focus of this listing (zpf_display_save).
    public func displayState() throws -> DisplayState {
        var state: OpaquePointer?
        try EngineError.check(zpf_display_save(handle, &state), context: engine.handle)
        guard let state else { throw EngineError.contract(L("No display state")) }
        return DisplayState(state)
    }
    /// Applies a state to this listing, after its sort (zpf_display_restore);
    /// none is upstream's empty state: the first row focused, not selected.
    /// In alternative selection mode the marked items are not selected.
    public func restore(_ state: DisplayState?, alternative: Bool) throws {
        try EngineError.check(
            zpf_display_restore(handle, state?.handle, alternative ? 1 : 0), context: engine.handle)
    }
    /// A key on the list (zpf_display_key): the display row to show, -1 for
    /// none; nil when it is not a list key.
    public func displayKey(_ key: Int64, _ modifiers: Int64, _ geometry: ZpfListGeometry) throws -> Int64? {
        var geometry = geometry
        var show: Int64 = -1
        let result = zpf_display_key(handle, key, modifiers, &geometry, &show)
        if result == ZPFM_ERR_NOT_SUPPORTED { return nil }
        try EngineError.check(result, context: engine.handle)
        return show
    }
    /// A left press on a display row, -1 for blank space (zpf_display_press).
    public func displayPress(_ row: Int64, _ modifiers: Int64, alternative: Bool) throws {
        try EngineError.check(
            zpf_display_press(handle, row, modifiers, alternative ? 1 : 0), context: engine.handle)
    }
    /// Upstream's ".." item shown as row 0, before the items
    /// (zpf_display_parent); set before restore.
    public func displayParent(_ shown: Bool) throws {
        try EngineError.check(zpf_display_parent(handle, shown ? 1 : 0), context: engine.handle)
    }
    /// The selection band (zpf_display_band): BEGIN, the rows covered at
    /// each MOVE, END.
    public func displayBand(_ phase: Int64, _ rows: [Int64], _ modifiers: Int64) throws {
        try EngineError.check(
            zpf_display_band(handle, phase, rows, Int64(rows.count), modifiers), context: engine.handle)
    }
    /// The list's own selection changed (accessibility, a programmatic
    /// selection): the display rows it selects, ".." included
    /// (zpf_display_native).
    public func displayNative(_ rows: [Int64], alternative: Bool) throws {
        try EngineError.check(
            zpf_display_native(handle, rows, Int64(rows.count), alternative ? 1 : 0), context: engine.handle)
    }
    /// Whether ".." has the focus and whether it is selected.
    public func parentState() -> (focused: Bool, selected: Bool) {
        var focused: Int64 = 0, selected: Int64 = 0
        guard zpf_display_parent_state(handle, &focused, &selected) == ZPFM_OK else { return (false, false) }
        return (focused != 0, selected != 0)
    }
}

/// A pane's Tree view (zpfm_tree.h): its expansions, remembered for the
/// session per folder, and the changes made to a folder listed as a tree. The
/// cancel callback, when given, is asked as folders are listed.
public final class Tree {
    private let handle: OpaquePointer
    public typealias Cancel = (@convention(c) (UnsafeMutableRawPointer?) -> Int64)?
    public init() throws {
        var tree: OpaquePointer?
        try EngineError.check(zpf_tree_new(&tree))
        guard let tree else { throw EngineError.contract(L("No tree state")) }
        handle = tree
    }
    deinit { zpf_tree_free(handle) }
    /// Lists folder, opened at location (the route's PATH), as Tree view
    /// shows it, with the selected items state keeps; false when it is not
    /// listed so (Volumes: Details).
    public func list(
        _ location: String, _ folder: Folder, state: DisplayState?, cancel: Cancel = nil,
        data: UnsafeMutableRawPointer? = nil
    ) throws -> Bool {
        let result = try withEngineText(location) {
            zpf_tree_list(handle, $0, folder.handle, state?.handle, cancel, data)
        }
        if result == ZPFM_ERR_NOT_SUPPORTED { return false }
        try EngineError.check(result, context: folder.engine.handle)
        return true
    }
    /// Expands or collapses item (all: Expand All, Collapse All).
    public func change(
        _ folder: Folder, _ item: Int64, expand: Bool, all: Bool, cancel: Cancel = nil,
        data: UnsafeMutableRawPointer? = nil
    ) throws {
        let how = all ? ZPF_TREE_ALL : ZPF_TREE_ONE
        try EngineError.check(
            expand
                ? zpf_tree_expand(handle, folder.handle, item, how, cancel, data)
                : zpf_tree_collapse(handle, folder.handle, item, how), context: folder.engine.handle)
    }
    /// Left and Right in Tree view (zpf_tree_key): the display row to show,
    /// -1 for none.
    public func key(
        _ folder: Folder, _ key: Int64, _ modifiers: Int64, _ geometry: ZpfListGeometry, cancel: Cancel = nil,
        data: UnsafeMutableRawPointer? = nil
    ) throws -> Int64 {
        var geometry = geometry
        var show: Int64 = -1
        try EngineError.check(
            zpf_tree_key(handle, folder.handle, key, modifiers, &geometry, &show, cancel, data),
            context: folder.engine.handle)
        return show
    }
}

extension Folder {
    /// A shown item's place in the tree (zpf_tree_item); nil outside Tree view.
    public func treeItem(_ item: Int64) -> ZpfTreeItem? {
        var shown = ZpfTreeItem()
        shown.struct_size = Int64(MemoryLayout<ZpfTreeItem>.size)
        return zpf_tree_item(handle, item, &shown) == ZPFM_OK ? shown : nil
    }
    /// A seam, nil until a test sets it: the result the question's count
    /// (treeQuestion) fails with before the core is asked.
    nonisolated(unsafe) public static var treeQuestionFailure: Int64?
    /// How many selected items hidden in collapsed folders a command that
    /// removes the items it acts on asks about first (zpf_tree_question). A
    /// count that cannot be read throws, never "none hidden".
    public func treeQuestion(_ symbol: String) throws -> Int64 {
        if let failure = Self.treeQuestionFailure { try EngineError.check(failure) }
        var hidden: Int64 = 0
        try EngineError.check(
            engineResult([symbol]) { zpf_tree_question(handle, $0[0], &hidden) }, context: engine.handle)
        return hidden
    }
    /// The question's words (zpf_tree_question_text); out of memory throws.
    public static func treeQuestionText(_ hidden: Int64) throws -> String {
        let worded = coreTextResult { zpf_tree_question_text(hidden, $0, $1, $2, $3) }
        if worded.result != ZPFM_OK { throw EngineError(code: worded.result) }
        return worded.text
    }
    /// Every mark cleared, as a command clears what it acted on (upstream's
    /// KillSelection): in Tree view the hidden items' too; in alternative
    /// selection mode the selection stays.
    public func clearMarks(alternative: Bool) throws {
        try EngineError.check(zpf_display_clear(handle, alternative ? 1 : 0), context: engine.handle)
    }
    /// The folders below this one Auto Refresh watches in Flat View and Tree
    /// view (zpf_watch_subfolders), by their paths below it, nearest first.
    public func watchedSubfolders() throws -> [String] {
        var list: OpaquePointer?
        try EngineError.check(zpf_watch_subfolders(handle, &list), context: engine.handle)
        defer { zpf_watch_free(list) }
        return (0..<max(0, zpf_watch_count(list))).compactMap { index in
            var path: UnsafePointer<CChar>?
            guard zpf_watch_entry(list, index, &path) == ZPFM_OK, let path else { return nil }
            return String(cString: path)
        }
    }
}

/// A pane's Flat View settings, one for folders on disk and one for
/// archives, as upstream's _flatModeForDisk and _flatModeForArc
/// (zpfm_navigation.h, ZpfFlatView).
public struct FlatSettings: Sendable, Equatable {
    public var disk = false
    public var archive = false
    public init(disk: Bool = false, archive: Bool = false) {
        self.disk = disk
        self.archive = archive
    }
}

/// Where a pane goes (zpfm_navigation.h, ZpfRouteRequest).
public struct RouteRequest: Sendable {
    public let kind: Int64
    public let text: String
    public let format: String
    public let reach: Int64
    public let folder: Bool
    public let flat: FlatSettings
    /// A path the user gave: reach is ZPF_NAVIGATION_NEAREST, _START or _EXACT.
    public static func path(_ text: String, reach: Int64, flat: FlatSettings) -> RouteRequest {
        RouteRequest(kind: ZPF_ROUTE_GO_PATH, text: text, format: "", reach: reach, folder: false, flat: flat)
    }
    /// An item of the folder shown, by its NAME (in Volumes, its PATH).
    public static func child(_ name: String, folder: Bool, format: String = "", flat: FlatSettings)
        -> RouteRequest
    {
        RouteRequest(
            kind: ZPF_ROUTE_GO_CHILD, text: name, format: format, reach: 0, folder: folder, flat: flat)
    }
    public static func parent(flat: FlatSettings) -> RouteRequest {
        RouteRequest(kind: ZPF_ROUTE_GO_PARENT, text: "", format: "", reach: 0, folder: false, flat: flat)
    }
    public static func refresh(flat: FlatSettings) -> RouteRequest {
        RouteRequest(kind: ZPF_ROUTE_GO_REFRESH, text: "", format: "", reach: 0, folder: false, flat: flat)
    }
    /// The same request in a list mode (zpf_list_mode_flat): in Tree view
    /// Flat View does not apply.
    public func inListMode(_ mode: Int64) -> RouteRequest {
        guard zpf_list_mode_flat(mode) == 0 else { return self }
        return RouteRequest(
            kind: kind, text: text, format: format, reach: reach, folder: folder, flat: FlatSettings())
    }
    func withRequest<T>(_ body: (UnsafePointer<ZpfRouteRequest>) throws -> T) throws -> T {
        try withEngineTexts([text, format]) { texts in
            var request = ZpfRouteRequest(
                struct_size: Int64(MemoryLayout<ZpfRouteRequest>.size), kind: kind, text: texts[0],
                format: texts[1], reach: reach, folder: folder ? 1 : 0, flat: flat.disk ? 1 : 0,
                flat_archive: flat.archive ? 1 : 0)
            return try body(&request)
        }
    }
}

/// A pane's route, as upstream's panel holds it: Volumes, a folder on disk, or
/// a folder inside an archive with the archives opened inside it, and the
/// nested levels the pane holds (zpfm_navigation.h). Read by a navigation
/// worker while the pane waits; the pane adopts the route the open reached.
public final class Route: @unchecked Sendable {
    fileprivate var handle: OpaquePointer?
    public init() throws {
        var route: OpaquePointer?
        try EngineError.check(zpf_route_new(&route))
        guard let route else { throw EngineError.contract(L("No route")) }
        handle = route
    }
    fileprivate init(owned: OpaquePointer) { handle = owned }
    deinit { if let handle { zpf_route_free(handle) } }
    /// Folders History through the route (zpf_route_visit): a listing, Auto
    /// Refresh's, or the pane hidden or shown again.
    public func visit(_ event: Int64, in engine: Engine) throws {
        guard let handle else { throw EngineError.contract(L("No route")) }
        try EngineError.check(zpf_route_visit(handle, engine.handle, event), context: engine.handle)
    }
    /// A seam, nil until a test sets it: the result a read of the route fails
    /// with before the core is asked (ZPFM_OK asks it). read names it
    /// ("text", "watch", "level" or "archive"), field is its field, part or
    /// index, and pass is 0 for the call that sizes the text, 1 for the fill.
    nonisolated(unsafe) public static var readFailure:
        ((_ read: String, _ field: Int64, _ pass: Int) -> Int64)?
    /// call's result, or the seam's failure for that read.
    private static func reading(
        _ read: String, _ field: Int64, _ buffer: UnsafeMutablePointer<CChar>?, _ call: () -> Int64
    ) -> Int64 {
        let failed = readFailure?(read, field, buffer == nil ? 0 : 1) ?? ZPFM_OK
        return failed == ZPFM_OK ? call() : failed
    }
    /// A route's text (zpf_route_text); "" for none. A failure of either call,
    /// out of memory included, is thrown.
    public func text(_ field: Int64) throws -> String {
        guard let handle else { return "" }
        let read = sizedText { buffer, size in
            Self.reading("text", field, buffer) { zpf_route_text(handle, field, buffer, size) }
        }
        try EngineError.check(read.result)
        return read.text
    }
    /// The PATH of an item of the folder shown, by its NAME (in Volumes the
    /// volume's path), for a path request (zpf_route_item_path).
    public func itemPath(_ name: String) throws -> String {
        guard let handle else { throw EngineError.contract(L("No route")) }
        return try withEngineText(name) { name in
            let size = zpf_route_item_path(handle, name, nil, 0)
            try EngineError.check(min(size, 0))
            return try withEngineStorage(size, of: CChar.self) { buffer -> String in
                let written = zpf_route_item_path(handle, name, buffer, size)
                try EngineError.check(min(written, 0))
                return String(cString: buffer)
            }
        }
    }
    /// That path for folder's focused item (folder being the one this route
    /// shows) when it is a folder, a volume in Volumes; nil for none, when
    /// nothing happens, as upstream (zpf_route_focused_folder).
    public func focusedFolder(_ folder: Folder) throws -> String? {
        guard let handle else { throw EngineError.contract(L("No route")) }
        let size = zpf_route_focused_folder(handle, folder.handle, nil, 0)
        try EngineError.check(min(size, 0))
        guard size > 0 else { return nil }
        return try withEngineStorage(size, of: CChar.self) { buffer -> String in
            let written = zpf_route_focused_folder(handle, folder.handle, buffer, size)
            try EngineError.check(min(written, 0))
            return String(cString: buffer)
        }
    }
    /// The path the free-space line is for (zpf_space_path): the folder
    /// shown, in an archive the outer archive's file, in Volumes folder's
    /// focused volume; "" for none.
    public func spacePath(_ folder: Folder) -> String {
        sizedText { zpf_space_path(handle, folder.handle, $0, $1) }.text
    }
    /// The path box's list as upstream drops it down (zpf_route_address_list):
    /// each entry's kind (ZPF_ADDRESS_*), indent, label ("" for Documents and
    /// Volumes, which the pane words) and the path it opens; and why the
    /// volumes are missing (ZPFM_OK when listed). Out of memory is thrown.
    public func addressList() throws -> (
        entries: [(kind: Int64, indent: Int, label: String, path: String)], volumes: Int64
    ) {
        var list: OpaquePointer?
        try EngineError.check(zpf_route_address_list(handle, &list))
        guard let list else { throw EngineError.contract(L("No route")) }
        defer { zpf_address_list_free(list) }
        var entries: [(kind: Int64, indent: Int, label: String, path: String)] = []
        for index in 0..<max(0, zpf_address_list_count(list)) {
            var entry = ZpfAddressEntry()
            try EngineError.check(zpf_address_list_entry(list, index, &entry))
            entries.append(
                (
                    entry.kind, Int(entry.indent), entry.label.map { String(cString: $0) } ?? "",
                    entry.path.map { String(cString: $0) } ?? ""
                ))
        }
        return (entries, zpf_address_list_volumes(list))
    }
    /// A copy for the other pane to open from (Option+Left and Option+Right):
    /// it holds the nested levels this route shows until it is released
    /// (zpf_route_copy).
    public func copy() throws -> Route {
        var out: OpaquePointer?
        try EngineError.check(zpf_route_copy(handle, &out))
        guard let out else { throw EngineError.contract(L("No route")) }
        return Route(owned: out)
    }
    public var depth: Int { handle.map { max(0, Int(zpf_route_depth($0))) } ?? 0 }
    public var flat: Bool { handle.map { zpf_route_flat($0) == 1 } ?? false }
    /// The Flat View setting that applies where the route is, the archive one
    /// in an archive, else the disk one (zpf_flat_view); toggled first when
    /// asked.
    public func flatSetting(_ settings: inout FlatSettings, toggle: Bool = false) -> Bool {
        var flat = ZpfFlatView(disk: settings.disk ? 1 : 0, archive: settings.archive ? 1 : 0)
        let setting = zpf_flat_view(handle, &flat, toggle ? ZPF_FLAT_VIEW_TOGGLE : ZPF_FLAT_VIEW_SETTING)
        settings = FlatSettings(disk: flat.disk != 0, archive: flat.archive != 0)
        return setting == 1
    }
    public func leaving(_ request: RouteRequest) throws -> Int {
        guard let handle else { return 0 }
        let count = try request.withRequest { zpf_route_leaving(handle, $0) }
        try EngineError.check(min(count, 0))
        return Int(count)
    }
    /// Whether an open of the request may read an archive (a worker with
    /// progress runs it); only 0 is a folder on disk. A probe that fails is
    /// thrown, before anything opens; out of memory (the request's path)
    /// ends 7zpfm at the fatal exit (outOfMemoryExit).
    public func readsArchive(_ request: RouteRequest) throws -> Bool {
        guard let handle else { return false }
        let reads = try exitingOnOutOfMemory {
            try request.withRequest { pointer in
                Self.reading("archive", 0, nil) { zpf_route_reads_archive(handle, pointer) }
            }
        }
        if reads == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        try EngineError.check(min(reads, 0))
        return reads != 0
    }
    /// What Auto Refresh watches for the folder the route shows, or for the
    /// one request will show (zpf_route_watch): the path on disk and the one
    /// entry of it that counts, if any; nil for nothing to watch (Volumes,
    /// ZPFM_ERR_NOT_SUPPORTED). Any other failure of either call is thrown;
    /// out of memory (a disk path and entry, which the kernel bounds) ends
    /// 7zpfm at the fatal exit (outOfMemoryExit).
    public func watch(_ request: RouteRequest? = nil) throws -> (path: String, entry: String?)? {
        guard let handle else { return nil }
        func part(_ which: Int64, _ pointer: UnsafePointer<ZpfRouteRequest>?) throws -> String? {
            let read = sizedText { buffer, size in
                Self.reading("watch", which, buffer) { zpf_route_watch(handle, pointer, which, buffer, size) }
            }
            if read.result == ZPFM_ERR_NOT_SUPPORTED { return nil }
            if read.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
            try EngineError.check(read.result)
            return read.text
        }
        func parts(_ pointer: UnsafePointer<ZpfRouteRequest>?) throws -> (path: String, entry: String?)? {
            guard let path = try part(ZPF_REFRESH_WATCH_PATH, pointer) else { return nil }
            guard !path.isEmpty, let entry = try part(ZPF_REFRESH_WATCH_ENTRY, pointer) else {
                throw EngineError(code: ZPFM_ERR_INTERNAL)
            }
            return (path, entry.isEmpty ? nil : entry)
        }
        guard let request else { return try parts(nil) }
        return try exitingOnOutOfMemory { try request.withRequest { try parts($0) } }
    }
    /// A level, for the question asked when the pane leaves it, and for its
    /// write-back. A failure of either call, out of memory included, is
    /// thrown.
    public func level(_ index: Int) throws -> (identity: ArchiveReadIdentity?, name: String) {
        guard let handle else { return (nil, "") }
        // Each call gives a copy of the level's identity: the last one is kept.
        var identity: OpaquePointer?
        defer { if let identity { zpf_operation_identity_free(identity) } }
        let read = sizedText { buffer, size in
            if let identity { zpf_operation_identity_free(identity) }
            identity = nil
            return Self.reading("level", Int64(index), buffer) {
                zpf_route_level(handle, Int64(index), &identity, buffer, size)
            }
        }
        try EngineError.check(read.result)
        guard let kept = identity else { throw EngineError(code: ZPFM_ERR_INTERNAL) }
        identity = nil
        return (ArchiveReadIdentity(owned: kept), read.text)
    }
    public func leave(_ index: Int, discard: Bool, updated: Bool) {
        guard let handle else { return }
        _ = zpf_route_leave(handle, Int64(index), discard ? 1 : 0, updated ? 1 : 0)
    }
    /// Opens a request from this route (unchanged), asking for passwords
    /// itself; the folder belongs to engine, the route reached is for
    /// adopt().
    public func open(
        _ request: RouteRequest, in engine: Engine, callbacks: UnsafePointer<ZpfmReadCallbacks>?,
        prompts: inout Int
    ) throws -> (folder: Folder, reached: Route) {
        var folder: OpaquePointer?
        var reached: OpaquePointer?
        var asked: Int64 = 0
        let result = try request.withRequest {
            zpf_route_open(handle, engine.handle, $0, callbacks, &folder, &reached, &asked)
        }
        prompts = Int(asked)
        try EngineError.check(result, context: engine.handle)
        guard let folder, let reached else {
            if let folder { _ = zpfm_folder_close(engine.handle, folder) }
            if let reached { zpf_route_free(reached) }
            throw EngineError.contract(L("Open returned no folder"))
        }
        return (Folder(engine: engine, handle: folder), Route(owned: reached))
    }
    /// The pane shows reached's folder now; reached is used up. A route
    /// that refuses it (zpf_route_adopt: a changed level left unasked) throws
    /// with nothing changed, reached still its own.
    public func adopt(_ reached: Route) throws {
        guard let handle, let other = reached.handle else { return }
        try EngineError.check(zpf_route_adopt(handle, other))
        reached.handle = nil
    }
}

extension Naming {
    /// A seam, nil until a test sets it: the result a conversion in direction
    /// (ZPF_ARCHIVE_NAME_*) fails with before the core is asked (ZPFM_OK
    /// asks it).
    nonisolated(unsafe) public static var nameFailure: ((_ direction: Int64) -> Int64)?
    /// name converted in direction (zpf_archive_name); a conversion that
    /// fails, out of memory included, is thrown, never the name unconverted.
    private static func converted(_ name: String, _ direction: Int64) throws -> String {
        try EngineError.check(nameFailure?(direction) ?? ZPFM_OK)
        var result = ZPFM_OK
        let made = try withEngineText(name) { name in
            text(&result) { zpf_archive_name(name, direction, $0, $1) }
        }
        guard let made else { throw EngineError(code: result) }
        return made
    }
    /// An archive item's NAME as the pane shows it (zpf_archive_name). Sized
    /// by the archive's name: out of memory is thrown, and the view that
    /// shows it is left unlisted.
    public static func archiveShown(_ name: String) throws -> String {
        try converted(name, ZPF_ARCHIVE_NAME_SHOWN)
    }
    /// A name the user gave, as an archive item's NAME. A typed name is
    /// small: out of memory ends 7zpfm at the fatal exit (outOfMemoryExit).
    public static func archiveItem(_ name: String) throws -> String {
        try exitingOnOutOfMemory { try converted(name, ZPF_ARCHIVE_NAME_ITEM) }
    }
    /// Where a copy out of the archive writes an item named name (a '/' in a
    /// name written '_'), the file a frontend names when it exported it. Its
    /// failure, out of memory included, is the export's, and is thrown.
    public static func archiveWritten(_ name: String) throws -> String {
        try converted(name, ZPF_ARCHIVE_NAME_WRITTEN)
    }
}

/// A command's plan, as the core gives it for every frontend
/// (zpf_command_plan): the step it is at and, after each step's result, the
/// next, worded in the catalogue's words. The frontend does each step.
public final class CommandPlan {
    private var plan: OpaquePointer?
    public private(set) var step = ZpfPlanStep()
    private let lookup = NativeTextLookup()
    private var borrowed: Route?  // the route a plan for leaving levels acts on
    /// symbol's plan for the panel of index pane, its folder here, shown as
    /// path, and the other panel's there (nil with one panel shown); the core
    /// reads the folders' selections now, not after. A drop's: here nil,
    /// items its paths and path the folder its plan names.
    /// flags and result are the input's, as symbol's plan names them.
    public init(
        _ symbol: String, pane: Int, here: Folder?, path: String, there: Folder?, items: [String] = [],
        flags: Int64 = 0, result given: Int64 = ZPFM_OK
    ) throws {
        var made: OpaquePointer?
        let result = try withEngineTexts([symbol, path] + items) { text in
            Array(text.dropFirst(2)).withUnsafeBufferPointer { list in
                var input = ZpfPlanInput(
                    panel: Int64(pane), folder: here?.handle, other: there?.handle, flags: flags,
                    argument: text[1],
                    get: nil, result: given, items: items.isEmpty ? nil : list.baseAddress,
                    count: Int64(list.count))
                return zpf_command_plan(text[0], &input, NativeTextLookup.callback, lookup.user, &made, &step)
            }
        }
        plan = made
        if result != ZPFM_OK { throw EngineError(code: result) }
    }
    /// The plan for the levels route leaves, innermost first
    /// (zpf_route_leave_plan): count of its innermost levels, from the panel
    /// of index pane. The plan holds the route until it is freed.
    public init(leaving route: Route, count: Int, pane: Int = 0) throws {
        var made: OpaquePointer?
        let result = zpf_route_leave_plan(
            route.handle, Int64(pane), Int64(count), NativeTextLookup.callback, lookup.user, &made, &step)
        plan = made
        borrowed = route
        if result != ZPFM_OK { throw EngineError(code: result) }
    }
    deinit { zpf_command_plan_free(plan) }
    /// The step after this one ended with result; text is what a dialog gave
    /// back. A plan that cannot go on (out of memory) throws, and is over.
    public func next(_ result: Int64, _ text: String? = nil) throws {
        let next = try withEngineTexts([text]) { given in
            zpf_command_plan_next(plan, result, given[0], NativeTextLookup.callback, lookup.user, &step)
        }
        if next != ZPFM_OK { throw EngineError(code: next) }
    }
    public var title: String { String(cString: step.title) }
    public var text: String { String(cString: step.text) }
    public var path: String { String(cString: step.path) }
    public var name: String { String(cString: step.name) }
    /// The items the step acts on, as the plan names them.
    public var items: [String] { (0..<Int(step.count)).map { String(cString: step.items[$0]!) } }
}
