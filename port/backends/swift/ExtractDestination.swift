import CZpfm
import Foundation
import Zpfm

/// The Extract destination, as the core gives it (zpfm_extract.h,
/// zpfm_extract_run.h): the folder box as the dialog opens, the folder its
/// fields name, and the folder made for an extraction. The folder proposed is
/// Extract's plan's (zpf_command_plan).
enum ExtractDestination {
    /// The folder box's text as the dialog opens: the folder, or with the
    /// separate folder off the whole path, the archive's folder included.
    static func opening(folder: String, name: String, split: Bool) -> (path: String?, result: Int64) {
        path([folder, name]) { text, out, capacity in
            zpf_extract_open_text(text[0], text[1], split ? 1 : 0, out, capacity)
        }
    }
    /// The folder the dialog's fields name, a relative folder against base
    /// (the proposal); name is nil for none.
    static func destination(base: String, directory: String, name: String?) -> (path: String?, result: Int64)
    {
        path([base, directory, name]) { text, out, capacity in
            zpf_extract_destination(text[0], text[1], text[2], out, capacity)
        }
    }
    /// Makes the folder an extraction writes into: the folders that exist are
    /// taken through links, missing ones made without, and leaf (a name the
    /// operation derived) beneath them, never through a link. A failure is
    /// reported through callbacks in upstream's words.
    static func make(
        _ destination: String, leaf: String? = nil, _ callbacks: UnsafePointer<ZpfmUpdateCallbacks>
    )
        -> (path: String?, result: Int64)
    {
        path([destination, leaf]) { text, out, capacity in
            zpf_extract_destination_make(text[0], text[1], callbacks, out, capacity)
        }
    }

    /// A path the core gives from texts (the buffer convention), or the reason
    /// it could not: a text holding a NUL is ZPFM_ERR_TEXT_NUL.
    private static func path(
        _ texts: [String?], _ call: ([UnsafePointer<CChar>?], UnsafeMutablePointer<CChar>?, Int64) -> Int64
    ) -> (path: String?, result: Int64) {
        do {
            return try withEngineTexts(texts) { text in
                let read = sizedText { call(text, $0, $1) }
                return (read.result == ZPFM_OK ? read.text : nil, read.result)
            }
        } catch let error as EngineError {
            return (nil, error.code)
        } catch {
            return (nil, ZPFM_ERR_INTERNAL)
        }
    }
}
