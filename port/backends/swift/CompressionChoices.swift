import AppKit
import CZpfm
import Zpfm

/// Reusable presentation only. The core owns every choice and dependency, and
/// keeps each format's choices once loaded. This view never submits work.
@MainActor final class CompressionChoices: NSView {
    typealias Field = CompressionModel.Field
    let model: CompressionModel
    private(set) var controls: [Field: NSPopUpButton] = [:]
    private(set) var labels: [Field: NSTextField] = [:]
    let compressMemory = NSTextField(labelWithString: "")
    let decompressMemory = NSTextField(labelWithString: "")
    let decompressLabel = NSTextField(labelWithString: LD("Memory usage for Decompressing:"))
    let errorLabel = NSTextField(wrappingLabelWithString: "")
    private(set) var encryption: CompressionEncryption!
    private var memoryRows: [NSView] = []
    /// After a format change, with the format left.
    var didChangeFormat: ((String) throws -> Void)?
    var didRefresh: (() -> Void)?
    /// After a choice that could not be shown whole, the controls disabled:
    /// nothing the dialog shows may be accepted.
    var didFail: (() -> Void)?

    /// cpus 0 and ramBytes -1 take this machine's.
    init(cpus: Int64 = 0, ramBytes: Int64 = -1, encryptionContainer: NSStackView? = nil) throws {
        model = try CompressionModel(cpus: cpus, ramBytes: ramBytes)
        super.init(frame: .zero)
        nativeLiteralField(compressMemory)
        nativeLiteralField(decompressMemory)
        let captions = [
            LD("Archive &format:"), LD("Compression &level:"), LD("Compression &method:"),
            LD("&Dictionary size:"), LD("&Word size:"), LD("&Solid Block size:"),
            LD("Number of CPU &threads:"), LD("Memory usage for Compressing:"), LD("&Encryption method:")
        ]
        let stack = NSStackView()
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 10
        // Keep the choice column aligned while allowing translated captions to grow.
        let columnCaptions = Array(captions.prefix(8)) + [LD("Model &order:")]
        let labelWidth = max(
            245,
            columnCaptions.map {
                ceil(NSTextField(labelWithString: $0).intrinsicContentSize.width)
            }.max() ?? 245)
        for (index, field) in Field.allCases.enumerated() {
            let label = NSTextField(labelWithString: captions[index])
            let popup = NSPopUpButton(frame: .zero, pullsDown: false)
            popup.userInterfaceLayoutDirection = .leftToRight
            popup.menu?.userInterfaceLayoutDirection = .leftToRight
            popup.tag = index
            popup.target = self
            popup.action = #selector(changed(_:))
            popup.setAccessibilityLabel(captions[index])
            controls[field] = popup
            labels[field] = label
            let row = NSStackView(views: [label, popup])
            row.spacing = 12
            let width =
                field == .cipher && encryptionContainer != nil
                ? max(145, ceil(label.intrinsicContentSize.width)) : labelWidth
            label.widthAnchor.constraint(equalToConstant: width).isActive = true
            popup.widthAnchor.constraint(
                equalToConstant: encryptionContainer != nil
                    ? (field == .cipher ? 150 : (field == .threads ? 185 : 235)) : 235
            ).isActive = true
            if field == .cipher {
                encryption = CompressionEncryption(cipherRow: row)
                (encryptionContainer ?? stack).addArrangedSubview(encryption)
            } else {
                stack.addArrangedSubview(row)
            }
            if field == .memoryLimit {
                stack.addArrangedSubview(compressMemory)
                let decompressRow = NSStackView(views: [decompressLabel, decompressMemory])
                decompressRow.spacing = 12
                stack.addArrangedSubview(decompressRow)
                memoryRows = [row, compressMemory, decompressRow]
            }
        }
        errorLabel.textColor = .systemRed
        stack.addArrangedSubview(errorLabel)
        stack.translatesAutoresizingMaskIntoConstraints = false
        addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: trailingAnchor),
            stack.topAnchor.constraint(equalTo: topAnchor),
            stack.bottomAnchor.constraint(equalTo: bottomAnchor)
        ])
        try refresh()
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) has not been implemented") }

    func snapshot() throws -> CompressionModel.Snapshot { try model.snapshot() }

    func setSingleFile(_ single: Bool) throws {
        try model.setSingleFile(single)
        try refresh()
    }

    func parameters(_ draft: String) throws -> [CompressionModel.Parameter] { try model.parameters(draft) }

    /// Restore labels rather than indices, which vary with format and hardware.
    /// Automatic choices retain their meaning across changes in CPU/RAM counts.
    func restore(_ values: [Field: String]) throws {
        for field in Field.allCases {
            guard let wanted = values[field] else { continue }
            let choice = try model.snapshot().fields[field]!
            if let index = choice.values.firstIndex(where: {
                $0 == wanted || (wanted == "*" && $0.hasPrefix("* "))
            }) {
                try model.select(field, index: Int64(index))
            }
        }
        try refresh()
    }

    /// Selects a format as the user would choose it (the format an Add
    /// history entry names, or Browse's): true once it is chosen and shown,
    /// false when it is not, which leaves the draft as it was.
    func chooseFormat(_ index: Int) -> Bool {
        guard let popup = controls[.format], popup.isEnabled, index < popup.numberOfItems else {
            return false
        }
        popup.selectItem(at: index)
        return choose(.format, popup)
    }
    @objc private func changed(_ sender: NSPopUpButton) {
        guard Field.allCases.indices.contains(sender.tag) else { return }
        let field = Field.allCases[sender.tag]
        guard controls[field] === sender, sender.isEnabled else { return }
        choose(field, sender)
    }
    /// The model's choice of what sender shows and its whole projection (the
    /// controls, and a format's Parameters text and archive name) as one step;
    /// out of memory ends 7zpfm in the model, at the fatal exit. A choice not
    /// made shows the model's again; one made but not shown whole, or a display
    /// that cannot be restored, disables the controls and calls didFail.
    @discardableResult private func choose(_ field: Field, _ sender: NSPopUpButton) -> Bool {
        var made = false
        do {
            let current = try model.snapshot()
            // The format already chosen is no change, as Qt's combo reports none.
            if field == .format && sender.indexOfSelectedItem == current.fields[.format]?.selectedIndex {
                return true
            }
            try model.select(field, index: Int64(sender.indexOfSelectedItem))
            made = true
            try refresh()
            if field == .format { try didChangeFormat?(current.fields[.format]?.selected ?? "") }
            return true
        } catch {
            var restored = !made
            if restored {
                do { try refresh() } catch { restored = false }
            }
            if !restored {
                controls.values.forEach { $0.isEnabled = false }
                didFail?()
            }
            errorLabel.stringValue = L("Cannot update compression choices: %1", errorText(error))
            errorLabel.isHidden = false
            return false
        }
    }
    private func refresh() throws {
        let value = try model.snapshot()
        for field in Field.allCases {
            let choice = value.fields[field]!
            let popup = controls[field]!
            popup.removeAllItems()
            popup.addItems(withTitles: choice.displayValues)
            if !choice.values.isEmpty { popup.selectItem(at: choice.selectedIndex) }
            popup.isEnabled = choice.enabled
        }
        compressMemory.stringValue = value.info.compressText
        decompressMemory.stringValue = value.info.decompressText
        memoryRows.forEach { $0.isHidden = value.info.capabilities & Int64(ZPF_C_MEMORY) == 0 }
        encryption.synchronize(capabilities: value.info.capabilities)
        errorLabel.stringValue = ""
        errorLabel.isHidden = true
        didRefresh?()
    }
}
