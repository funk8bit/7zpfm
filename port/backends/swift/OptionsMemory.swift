import AppKit
import CZpfm
import Zpfm

/// Native presentation of the existing RAR decoder request policy.
@MainActor final class OptionsMemoryPage {
    /// The page's controls (zpf_options_layout_row): the check boxes, the
    /// limit's heading, and the limit with its key and default.
    static let rows = OptionsRow.page("IDD_SETTINGS")
    static let limit = rows.first { $0.kind == "limit" } ?? OptionsRow.id("IDX_SETTINGS_MEM_SET")
    static var key: String { limit.key }
    /// Upstream's Settings page (zpf_memory_limit_field): the arrows go to the
    /// RAM less 1 GB, a typed value to 1 << 30, and the RAM follows the field.
    static let field: (most: Int64, typed: Int64, unit: String) = {
        var most: Int64 = 64
        var typed: Int64 = 1 << 30
        let unit = coreText { zpf_memory_limit_field(&most, &typed, $0, $1, $2, $3) }
        return (most, typed, unit)
    }()
    static var maximum: Int64 { field.typed }
    /// Each check box with its row: upstream's display preferences, then
    /// 7zpfm's drag mode.
    let checks = OptionsMemoryPage.rows.filter { $0.kind == "check" }.map { (row: $0, box: $0.checkbox()) }
    func box(_ id: String) -> NSButton { checks.first { $0.row.id == id }?.box ?? NSButton() }
    /// Upstream's display preferences, which apply to both panes.
    var preferences: [NSButton] { checks.filter { $0.row.id.hasPrefix("IDX_") }.map(\.box) }
    var showDots: NSButton { box("IDX_SETTINGS_SHOW_DOTS") }
    var realIcons: NSButton { box("IDX_SETTINGS_SHOW_REAL_FILE_ICONS") }
    var fullRow: NSButton { box("IDX_SETTINGS_FULL_ROW") }
    var grid: NSButton { box("IDX_SETTINGS_SHOW_GRID") }
    var singleClick: NSButton { box("IDX_SETTINGS_SINGLE_CLICK") }
    var alternative: NSButton { box("IDX_SETTINGS_ALTERNATIVE_SELECTION") }
    static var focusAvailable: Bool { true }
    var panelChanged: ((String, Bool) -> Void)?
    /// Upstream's check box, its colon alone (MY_CONTROL_CHECKBOX_COLON).
    let enabled = NSButton(checkboxWithTitle: OptionsMemoryPage.limit.label, target: nil, action: nil)
    let amount = NSTextField(string: String(OptionsMemoryPage.limit.value))
    let stepper = NSStepper()
    let scope = NSTextField(
        wrappingLabelWithString:
            L(
                "Applies to RAR5/RAR7 dictionary requests above 1 GiB during Test, hashing and extraction. Unchecked uses the 4 GiB handler default. Larger requests are refused. Other formats and total application RAM are not limited."
            ))
    var dragCompatibility: NSButton { box("ZPF_SETTINGS_DRAG_COMPATIBILITY") }
    let dragNote = NSTextField(
        wrappingLabelWithString:
            L(
                "Archive drags normally use native file promises. Compatibility mode extracts before dragging for receivers that require file URLs. Clipboard exports always extract first; published files are retained for their receivers."
            ))
    let view = NSStackView()
    var changed: (() -> Void)?
    private var readable = true

    init() {
        nativeLiteralField(amount)
        amount.formatter = NativeDigitsFormatter()
        view.orientation = .vertical
        view.alignment = .leading
        view.spacing = 8
        for button in preferences {
            button.toolTip = L("Applies to both panes after Apply or OK.")
            button.target = self
            button.action = #selector(panelToggled(_:))
            view.addArrangedSubview(button)
        }
        dragCompatibility.target = self
        dragCompatibility.action = #selector(panelToggled(_:))
        dragCompatibility.toolTip = L(
            "Applies to the next archive drag. External archive exports are Copy-only.")
        view.addArrangedSubview(dragCompatibility)
        view.addArrangedSubview(dragNote)
        let heading = Self.rows.first { $0.kind == "text" }?.label ?? ""
        view.addArrangedSubview(NSTextField(wrappingLabelWithString: L(heading)))
        enabled.setAccessibilityLabel(L("Limit dictionary size:"))
        amount.setAccessibilityLabel(L("Maximum dictionary size in GB"))
        amount.cell?.isScrollable = true
        amount.cell?.wraps = false
        amount.widthAnchor.constraint(equalToConstant: 120).isActive = true
        stepper.minValue = Double(Self.limit.least)
        stepper.maxValue = Double(Self.field.most)
        stepper.increment = 1
        stepper.valueWraps = false
        stepper.doubleValue = Double(Self.limit.value)
        stepper.setAccessibilityLabel(L("Adjust maximum dictionary size"))
        let row = NSStackView(views: [
            enabled, amount, stepper, NSTextField(labelWithString: Self.field.unit)
        ])
        row.spacing = 8
        view.addArrangedSubview(row)
        view.addArrangedSubview(scope)
        enabled.target = self
        enabled.action = #selector(toggle)
        stepper.target = self
        stepper.action = #selector(stepped)
    }
    /// As upstream's Settings page takes the field: its digits, a whole number
    /// up to 2^30, 0 included (zpf_memory_limit_parse), which reads back as no
    /// limit; the text typed, even if its editing has not ended. Out of memory
    /// copying the field, a dialog's, ends 7zpfm at the fatal exit
    /// (outOfMemoryExit).
    var parsed: Int64? {
        let text = amount.currentEditor()?.string ?? amount.stringValue
        var value: Int64 = 0
        let result = engineResult([text]) { zpf_memory_limit_parse($0[0], &value) }
        if result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        return result == ZPFM_OK ? value : nil
    }
    var draft: OptionValue { .number(ZPFM_SETTING_U32, enabled.state == .on ? (parsed ?? -1) : 0) }
    var validationError: String? {
        enabled.state == .on && parsed == nil
            ? L("Enter a whole dictionary size from 0 to %1 GB.", String(Self.maximum)) : nil
    }
    func load(_ value: Int64) {
        let specified = value != 0 && value != Int64(UInt32.max)
        enabled.state = specified ? .on : .off
        amount.stringValue = String(specified ? value : Self.limit.value)
        stepper.doubleValue = Double(specified ? value : Self.limit.value)
        updateControls(readable: readable)
    }
    func updateControls(readable: Bool) {
        self.readable = readable
        enabled.isEnabled = readable
        dragCompatibility.isEnabled = readable
        realIcons.isEnabled = readable
        showDots.isEnabled = readable
        fullRow.isEnabled = readable
        grid.isEnabled = readable
        singleClick.isEnabled = readable
        alternative.isEnabled = readable && Self.focusAvailable
        amount.isEnabled = readable && enabled.state == .on
        stepper.isEnabled = amount.isEnabled
    }
    func textChanged() {
        guard readable else { return }
        if let value = parsed { stepper.doubleValue = Double(value) }
        changed?()
    }
    @objc func panelToggled(_ sender: NSButton) {
        guard readable else { return }
        guard let row = checks.first(where: { $0.box === sender })?.row else { return }
        panelChanged?(row.key, sender.state == .on)
    }
    @objc func toggle() {
        updateControls(readable: readable)
        changed?()
    }
    @objc func stepped() {
        amount.stringValue = String(Int64(stepper.doubleValue))
        changed?()
    }
}
