import AppKit
import CZpfm
import Zpfm

/// Command preferences only; browsing and editing never launch a process.
@MainActor final class OptionsEditorPage: NSObject, NSTextFieldDelegate {
    /// The commands' rows (zpf_options_layout_row): View, Editor and Diff.
    static let rows = OptionsRow.page("IDD_EDIT").filter { $0.kind == "program" }
    let labels = OptionsEditorPage.rows.map { L($0.label) }
    let fields = OptionsEditorPage.rows.map { _ in NSTextField() }
    let buttons = OptionsEditorPage.rows.map { _ in NSButton(title: L("..."), target: nil, action: nil) }
    let view = NSStackView()
    let note = NSTextField(
        wrappingLabelWithString:
            L(
                "View (F3) and Edit (F4) open the focused file. Archive files use a recovery copy and confirmed writeback after you close the external document. Empty commands use TextEdit. A program in double quotes may be followed by arguments; otherwise the whole text is the program. No shell expansion occurs. Diff compares two files; archive inputs use recovery copies without writeback. Applications (.app) receive documents in a new instance; extra arguments go to that instance. Diff applications must support opening two documents; otherwise choose a compatible command-line tool. Saving a command does not run it."
            ))
    var changed: ((String, String) -> Void)?
    // A cancelled chooser supplies nil and leaves the draft untouched.
    lazy var choose: (Int) -> URL? = { [weak self] index in
        guard let self else { return nil }
        let panel = self.makeChooser(at: self.program(index))
        return panel.runModal() == .OK ? panel.url : nil
    }
    /// Where Browse starts, as upstream's Edit_BrowseForFile: the program
    /// field index names, found on PATH (zpf_command_browse_start); a panel
    /// takes no name, so only a path's folder. Out of memory, a dialog's,
    /// ends 7zpfm at the fatal exit (outOfMemoryExit).
    func program(_ index: Int) -> String? {
        let search = ProcessInfo.processInfo.environment["PATH"] ?? "/usr/bin:/bin"
        let found = try? exitingOnOutOfMemory {
            try withEngineTexts([fields[index].stringValue, search]) { text in
                sizedText { zpf_command_browse_start(text[0], text[1], $0, $1) }
            }
        }
        if found?.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        guard let found, found.result == ZPFM_OK, found.text.hasPrefix("/") else { return nil }
        return found.text
    }
    func makeChooser(at program: String? = nil) -> NSOpenPanel {
        let panel = NSOpenPanel()
        if let program { panel.directoryURL = fileURL(program).deletingLastPathComponent() }
        panel.title = L("Select application or executable")
        panel.message = L("Choose an application (.app) or a command-line executable.")
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        panel.allowsMultipleSelection = false
        panel.canCreateDirectories = false
        panel.treatsFilePackagesAsDirectories = false
        return panel
    }
    override init() {
        super.init()
        view.orientation = .vertical
        view.alignment = .leading
        view.spacing = 10
        for index in fields.indices {
            let field = fields[index], button = buttons[index]
            nativeLiteralField(field)
            field.delegate = self
            field.setAccessibilityLabel(labels[index])
            field.cell?.isScrollable = true
            field.cell?.wraps = false
            field.widthAnchor.constraint(greaterThanOrEqualToConstant: 380).isActive = true
            button.tag = index
            button.target = self
            button.action = #selector(browse(_:))
            button.setAccessibilityLabel([L("Browse viewer"), L("Browse editor"), L("Browse diff")][index])
            view.addArrangedSubview(NSTextField(labelWithString: labels[index]))
            let row = NSStackView(views: [field, button])
            row.spacing = 8
            view.addArrangedSubview(row)
        }
        view.addArrangedSubview(note)
    }
    func updateControls(readable: Bool) {
        for field in fields { field.isEnabled = readable }
        for button in buttons { button.isEnabled = readable }
    }
    func controlTextDidChange(_ obj: Notification) {
        guard let field = obj.object as? NSTextField, field.isEnabled,
            let index = fields.firstIndex(where: { $0 === field })
        else { return }
        changed?(Self.rows[index].key, field.stringValue)
    }
    @objc func browse(_ sender: NSButton) {
        guard sender.isEnabled, let index = buttons.firstIndex(where: { $0 === sender }),
            let url = choose(index)
        else { return }
        // As upstream's: the path chosen replaces the whole command
        // (zpf_command_browse_chosen); out of memory ends 7zpfm at the fatal
        // exit (outOfMemoryExit).
        let chosen = try? exitingOnOutOfMemory {
            try withEngineTexts([storedPath(url.path)]) { text in
                sizedText { zpf_command_browse_chosen(text[0], $0, $1) }
            }
        }
        if chosen?.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        guard let chosen, chosen.result == ZPFM_OK, !chosen.text.isEmpty else { return }
        fields[index].stringValue = chosen.text
        changed?(Self.rows[index].key, fields[index].stringValue)
    }
}
