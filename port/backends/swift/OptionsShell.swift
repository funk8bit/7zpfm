import AppKit
import CZpfm
import Zpfm

/// The 7-Zip page, as upstream's: Cascaded, Icons, Eliminate duplication and
/// the context menu's items, saved on Apply (each only once its control
/// changed); Finder Services take the place of the shell menu, registered at
/// once and shown or hidden in System Settings.
@MainActor final class OptionsShellPage: NSObject {
    let view = NSStackView()
    let registration: NativeDesktopRegistration
    let registerServices = NSButton(title: L("Register Finder Services"), target: nil, action: nil)
    let serviceSettings = NSButton(title: L("Services Settings…"), target: nil, action: nil)
    let serviceStatus = NSTextField(wrappingLabelWithString: "")
    /// The page's check boxes with their rows (zpf_options_layout_row), and
    /// the list's row.
    let checks = OptionsRow.page("IDD_MENU").filter { $0.kind == "check" }.map {
        (row: $0, box: $0.checkbox())
    }
    static let list =
        OptionsRow.page("IDD_MENU").first { $0.kind == "list" } ?? OptionsRow.id("IDL_SYSTEM_OPTIONS")
    func box(_ id: String) -> NSButton { checks.first { $0.row.id == id }?.box ?? NSButton() }
    var cascaded: NSButton { box("IDX_SYSTEM_CASCADED_MENU") }
    var icons: NSButton { box("IDX_SYSTEM_ICON_IN_MENU") }
    var elimDup: NSButton { box("IDX_EXTRACT_ELIM_DUP") }
    /// The list's rows (zpf_context_menu_row), each a check box with its bit;
    /// none when the list could not be read whole.
    private(set) var items: [(box: NSButton, bit: Int64)] = []
    /// A seam, nil until a test sets it: the result the list's row index
    /// reads instead, with no words.
    static var rowFailure: (index: Int, result: Int64)?
    /// A control's new value, as a draft of its key.
    var changed: ((String, OptionValue) -> Void)?

    init(registration: NativeDesktopRegistration = NativeDesktopRegistration()) {
        self.registration = registration
        super.init()
        view.orientation = .vertical
        view.alignment = .leading
        view.spacing = 8
        registerServices.target = self
        registerServices.action = #selector(registerFinder)
        registerServices.isEnabled = registration.application != nil
        serviceSettings.target = self
        serviceSettings.action = #selector(openServiceSettings)
        serviceStatus.stringValue = registration.serviceStatus
        let nativeButtons = NSStackView(views: [registerServices, serviceSettings])
        nativeButtons.spacing = 8
        view.addArrangedSubview(nativeButtons)
        view.addArrangedSubview(serviceStatus)
        serviceStatus.widthAnchor.constraint(equalTo: view.widthAnchor).isActive = true
        for box in checks.map(\.box) {
            box.target = self
            box.action = #selector(boxChanged(_:))
            view.addArrangedSubview(box)
        }
        view.addArrangedSubview(NSTextField(labelWithString: L(Self.list.label)))
        let list = NSStackView()
        list.orientation = .vertical
        list.alignment = .leading
        list.spacing = 2
        // The rows end past the last (NOT_FOUND). Out of memory, a dialog's,
        // ends 7zpfm at the fatal exit (outOfMemoryExit); after another
        // failure the list is not shown, its words in its place, so its bits
        // are never written from part of it.
        var rows: [(box: NSButton, bit: Int64)] = []
        var failure: Int64 = ZPFM_OK
        for index in 0... {
            var bit: Int64 = 0
            let read: (text: String, result: Int64) =
                Self.rowFailure.flatMap { $0.index == index ? (text: "", result: $0.result) : nil }
                ?? coreTextResult { zpf_context_menu_row(Int64(index), &bit, $0, $1, $2, $3) }
            if read.result == ZPFM_ERR_NOT_FOUND { break }
            if read.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
            guard read.result == ZPFM_OK else {
                failure = read.result
                break
            }
            let box = NSButton(checkboxWithTitle: read.text, target: self, action: #selector(itemChanged))
            box.state = .on
            rows.append((box, bit))
        }
        if failure == ZPFM_OK {
            items = rows
            for item in items { list.addArrangedSubview(item.box) }
        } else {
            list.addArrangedSubview(NSTextField(wrappingLabelWithString: resultText(failure)))
        }
        view.addArrangedSubview(list)
    }
    /// The page as the values read show it, number reading a key's.
    func load(_ number: (String) -> Int64) {
        for check in checks { check.box.state = number(check.row.key) != 0 ? .on : .off }
        let flags = number(Self.list.key)
        for item in items { item.box.state = flags & item.bit != 0 ? .on : .off }
    }
    func updateControls(readable: Bool) {
        for box in checks.map(\.box) + items.map(\.box) { box.isEnabled = readable }
    }
    /// Options/ContextMenu as upstream writes it: the checked rows' bits.
    var flags: Int64 { items.reduce(0) { $0 | ($1.box.state == .on ? $1.bit : 0) } }
    @objc func boxChanged(_ sender: NSButton) {
        guard let row = checks.first(where: { $0.box === sender })?.row else { return }
        changed?(row.key, .number(row.type, sender.state == .on ? 1 : 0))
    }
    @objc func itemChanged() {
        changed?(Self.list.key, .number(Self.list.type, flags))
    }
    @objc func registerFinder() {
        do {
            try registration.registerServices()
            serviceStatus.stringValue = registration.serviceStatus
        } catch { serviceStatus.stringValue = errorText(error) }
    }
    @objc func openServiceSettings() {
        let url = URL(string: "x-apple.systempreferences:com.apple.preference.keyboard?Services")!
        if !NSWorkspace.shared.open(url) {
            serviceStatus.stringValue = L(
                "Open System Settings > Keyboard > Keyboard Shortcuts > Services to show or hide 7zpfm actions."
            )
        }
    }
}
