import AppKit
import CZpfm
import Zpfm

/// A built-in help topic's words (zpf_help_text), shown in a window outside
/// any operation: out of memory ends 7zpfm at the fatal exit
/// (outOfMemoryExit), so the window never opens without them; any other
/// failure is said in their place.
@MainActor enum HelpText {
    /// A seam, nil until a test sets it: the result the words fail with
    /// before the core is asked.
    static var failure: Int64?
    static func topic(_ topic: Int64) -> String {
        let read =
            failure.map { (text: "", result: $0) } ?? coreTextResult { zpf_help_text(topic, $0, $1, $2, $3) }
        if read.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        return read.result == ZPFM_OK ? read.text : resultText(read.result)
    }
}

extension BrowserController {
    func installHelpMenu(in menu: NSMenu) {
        let help = NSMenu(title: L("Help"))
        let (key, modifiers) = NativeKeys.menuKey("IDM_HELP_CONTENTS")
        let contents = NSMenuItem(
            title: L("7zpfm Help"), action: #selector(showGeneralHelp), keyEquivalent: key)
        contents.keyEquivalentModifierMask = modifiers
        contents.target = self
        contents.toolTip = L("Read built-in guidance. No internet connection is required.")
        help.addItem(contents)
        let capabilities = NSMenuItem(
            title: L("macOS Capabilities…"),
            action: #selector(showNativeCapabilities), keyEquivalent: "")
        capabilities.target = self
        help.addItem(capabilities)
        help.addItem(.separator())
        let about = NSMenuItem(
            title: L("7zpfm..."), action: #selector(AboutController.showAbout(_:)), keyEquivalent: "")
        about.target = AboutController.self
        about.identifier = NSUserInterfaceItemIdentifier("IDM_ABOUT")
        help.addItem(about)
        let root = NSMenuItem(title: L("Help"), action: nil, keyEquivalent: "")
        root.submenu = help
        menu.addItem(root)
        NSApp.helpMenu = help
    }

    /// Availability describes the shipped adapter as well as the engine.
    /// A future engine stream bit alone must not advertise a native browser.
    func nativeCapabilitiesAlert() -> NSAlert {
        let alert = NSAlert()
        alert.messageText = L("macOS Capabilities")
        alert.informativeText = [
            L(
                "Bonjour discovery is not implemented. Use Volumes or enter a folder path to access mounted network folders. Mounted-folder access does not discover or connect network services."
            ),
            L("RAR reading is available. RAR creation is unavailable."),
            L(
                "Self-extracting archive creation is not currently supported."
            ),
            L(
                "Access-time preservation requires a supported operation and a filesystem mounted with noatime. Reading files for compression may update their last-access timestamps; preserving those timestamps is unavailable on macOS."
            )
        ].joined(separator: "\n\n")
        let rows = NSStackView()
        rows.orientation = .vertical
        rows.alignment = .leading
        rows.spacing = 8
        for title in [L("Alternate streams — unavailable"), L("Network discovery — unavailable")] {
            let button = NSButton(checkboxWithTitle: title, target: nil, action: nil)
            button.state = .off
            button.isEnabled = false
            rows.addArrangedSubview(button)
        }
        rows.frame = NSRect(x: 0, y: 0, width: 480, height: 52)
        alert.accessoryView = rows
        alert.addButton(withTitle: L("OK"))
        return alert
    }

    @objc func showNativeCapabilities() { nativeCapabilitiesAlert().runModalDeclining() }

    @objc func showGeneralHelp() {
        let alert = NSAlert()
        alert.messageText = L("7zpfm Help")
        // The guide both frontends show (zpf_help_text), then what is macOS's.
        alert.informativeText = [
            HelpText.topic(ZPF_HELP_CONTENTS),
            L(
                "Control-click also opens the context actions. About 7zpfm and Licences are in the application menu."
            )
        ].joined(separator: "\n\n")
        alert.addButton(withTitle: L("OK"))
        alert.runModalDeclining()
    }
}
