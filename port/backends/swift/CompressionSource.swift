import CZpfm
import Zpfm
import Foundation
import Darwin

/// Lexical capture only. The core reopens and checks the inputs when it runs,
/// and lists those it leaves out or refuses (links, special files, an archive
/// among them), as Qt's runs show; this value neither retains inode identities
/// nor authorizes writes.
struct CompressionSource: Sendable {
    let directory: String
    let names: [String]

    struct Failure: Error, CustomStringConvertible {
        let message: String
        var description: String { message }
    }

    init(directory: String, names: [String]) throws {
        guard try NameRules.valid(directory, ZPF_NAME_ABSOLUTE) else {
            throw Failure(
                message: L("Choose an absolute source directory without dot, parent or NUL components."))
        }
        // An item of the folder, or in Flat View its path from there, which the
        // core names in the archive as upstream does; a '\\' is part of a name.
        guard !names.isEmpty, try names.allSatisfy({ try NameRules.valid($0, ZPF_NAME_PATH) }) else {
            throw Failure(message: L("Select source items without empty names, traversal or NUL bytes."))
        }
        // A name given twice goes to the core, whose update refuses two of one
        // name as upstream's ("Duplicate filename on disk"); names are bytes at
        // the ABI, never normalized or collapsed.
        self.directory = directory
        self.names = names
    }

    /// Borrowed pointers are valid only during body. Invoke synchronously on the
    /// worker; never store the pointers or start asynchronous work in this closure.
    func withInputs<T>(
        _ body: (UnsafePointer<CChar>, UnsafePointer<UnsafePointer<CChar>?>, Int64) throws -> T
    ) throws -> T {
        try withEngineTexts([directory] + names) { texts in
            guard let source = texts[0] else { throw EngineError(code: ZPFM_ERR_INTERNAL) }
            return try Array(texts.dropFirst()).withUnsafeBufferPointer { buffer in
                try body(source, buffer.baseAddress!, Int64(buffer.count))
            }
        }
    }
}
