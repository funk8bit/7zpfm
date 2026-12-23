import AppKit
import CZpfm
import Zpfm

/// Pure draft validation. A returned expression owns its bytes and does not
/// imply that its destination or sources are suitable for archive creation.
enum CompressionVolumes {
    struct Failure: Error, CustomStringConvertible {
        let message: String
        var description: String { message }
    }

    /// The sizes asked for, as the core reads them: nil for none (empty, or
    /// "-" with no size before it), the trimmed text when they hold a size.
    static func prepare(_ draft: String) throws -> String? {
        let expression = draft.trimmingCharacters(in: .whitespacesAndNewlines)
        let split = engineResult([expression]) { zpf_archive_volume_split($0[0]) }
        if split == ZPFM_ERR_INVALID_ARG { throw Failure(message: L("Incorrect volume size")) }
        if split < 0 { throw Failure(message: resultText(split)) }
        return split > 0 ? expression : nil
    }
}

extension CompressionController {
    /// The field's text, live editor included.
    var volumeText: String { volumes.currentEditor()?.string ?? volumes.stringValue }
    /// The field's text where the format offers volumes (the core's
    /// capabilities), nil where it offers none: what OK's checks and the
    /// request both read, never the control's enablement, which a failed
    /// feedback read changes.
    func volumeDraft() throws -> String? {
        try choices.snapshot().info.capabilities & Int64(ZPF_C_VOLUMES) != 0 ? volumeText : nil
    }
    /// The volumes asked for (volumeDraft); nil where none are offered.
    func prepareVolumes() throws -> String? {
        try volumeDraft().flatMap { try CompressionVolumes.prepare($0) }
    }

    func refreshVolumeFeedback() {
        var diagnostic = ""
        do {
            let info = try choices.snapshot().info
            let supported = info.capabilities & Int64(ZPF_C_VOLUMES) != 0
            if !supported {
                // Abort the live editor before clearing, or it can restore a
                // hidden draft when focus changes after a format transition.
                volumes.abortEditing()
                volumes.stringValue = ""
            }
            volumes.isEnabled = supported
            // The update modes the format offers (the core's table: all four
            // for every format); as upstream's, splitting keeps the mode chosen.
            let modes = choices.model.updateModes
            update.isEnabled = modes & ~1 != 0
            if !update.isEnabled || modes & (1 << Int64(update.indexOfSelectedItem)) == 0 {
                update.selectItem(at: 0)
            }
            if supported { _ = try CompressionVolumes.prepare(volumeText) }
        } catch let error as CompressionVolumes.Failure {
            diagnostic = error.message
        } catch {
            volumes.isEnabled = false
            update.isEnabled = false
            diagnostic = L("Cannot validate volume sizes: %1", errorText(error))
        }
        volumeDiagnostic.stringValue = diagnostic
        volumeDiagnostic.toolTip = diagnostic.isEmpty ? nil : diagnostic
        volumeDiagnostic.setAccessibilityValue(diagnostic)
    }

    @objc func volumeChoiceChanged() { refreshVolumeFeedback() }
}
