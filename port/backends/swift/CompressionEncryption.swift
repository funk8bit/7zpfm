import Zpfm
import AppKit
import CZpfm

/// Operation-local text only. The dialog owner must call clearSecrets on every
/// dismissal; neither this view nor the choice panel persists credentials.
@MainActor final class CompressionEncryption: NSView {
    let title = NSTextField(labelWithString: LD("Encryption"))
    let password = NSSecureTextField(string: "")
    let reenter = NSSecureTextField(string: "")
    let visiblePassword = NSTextField(string: "")
    let visibleReenter = NSTextField(string: "")
    let showPassword = NSButton(checkboxWithTitle: LD("Show Password"), target: nil, action: nil)
    let headers = NSButton(checkboxWithTitle: LD("Encrypt file &names"), target: nil, action: nil)
    let reenterLabel = NSTextField(labelWithString: LD("Reenter password:"))
    private(set) var encryptionEnabled = false
    private(set) var revealed = false

    init(cipherRow: NSView) {
        super.init(frame: .zero)
        let stack = NSStackView()
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 8
        title.font = .boldSystemFont(ofSize: NSFont.systemFontSize)
        stack.addArrangedSubview(title)
        for (label, secure, plain) in [
            (NSTextField(labelWithString: LD("Enter &password:")), password, visiblePassword),
            (reenterLabel, reenter, visibleReenter)
        ] {
            let caption = label.stringValue
            stack.addArrangedSubview(label)
            secure.setAccessibilityLabel(caption)
            plain.setAccessibilityLabel(caption)
            for field in [secure as NSTextField, plain] {
                field.widthAnchor.constraint(equalToConstant: 300).isActive = true
                stack.addArrangedSubview(field)
            }
            plain.isHidden = true
        }
        showPassword.target = self
        showPassword.action = #selector(toggleVisibility(_:))
        stack.addArrangedSubview(showPassword)
        stack.addArrangedSubview(cipherRow)
        stack.addArrangedSubview(headers)
        stack.translatesAutoresizingMaskIntoConstraints = false
        addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: trailingAnchor),
            stack.topAnchor.constraint(equalTo: topAnchor),
            stack.bottomAnchor.constraint(equalTo: bottomAnchor)
        ])
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) has not been implemented") }

    /// Fetches live field-editor text, including edits not yet committed by
    /// focus. The core's checks compare them (or not, while shown) as bytes:
    /// never normalize or trim either field.
    var passwords: (password: String, confirmation: String) {
        encryptionEnabled ? typed : ("", "")
    }
    /// The fields' text, whatever the format: a disabled field keeps it.
    private var typed: (password: String, confirmation: String) {
        let first = revealed ? visiblePassword : password
        let second = revealed ? visibleReenter : reenter
        return (
            first.currentEditor()?.string ?? first.stringValue,
            second.currentEditor()?.string ?? second.stringValue
        )
    }

    /// A format that cannot encrypt disables the fields and keeps the
    /// passwords, as upstream's FormatChanged, which the next format that can
    /// encrypt takes again; `passwords` gives none meanwhile. Show Password and
    /// Encrypt file names keep their choice too.
    func synchronize(capabilities: Int64) {
        encryptionEnabled = capabilities & Int64(ZPF_C_ENCRYPT) != 0
        for field in [password, reenter, visiblePassword, visibleReenter] {
            field.isEnabled = encryptionEnabled
        }
        showPassword.isEnabled = encryptionEnabled
        // Encrypt file names keeps its choice for a format that can (upstream's
        // EncryptHeaders); a format that cannot hides it.
        let supportsHeaders = encryptionEnabled && capabilities & Int64(ZPF_C_HEADERS) != 0
        headers.isHidden = !supportsHeaders
        headers.isEnabled = supportsHeaders
    }

    /// Clears both passwords; the choices (Show Password, Encrypt file names)
    /// stay.
    func clearSecrets() {
        // Discard the field editor too: it must not commit an old password later.
        for field in [password, reenter, visiblePassword, visibleReenter] {
            if let editor = field.currentEditor() { editor.string = "" }
            field.abortEditing()
            field.stringValue = ""
        }
    }
    /// Shows the password, or hides it again, as the remembered choice says.
    func reveal(_ shown: Bool) {
        showPassword.state = shown ? .on : .off
        toggleVisibility(showPassword)
    }

    @objc func toggleVisibility(_ sender: NSButton) {
        let values = typed
        let first = revealed ? visiblePassword : password
        let second = revealed ? visibleReenter : reenter
        let focused = first.currentEditor() != nil ? 0 : (second.currentEditor() != nil ? 1 : nil)
        first.abortEditing()
        second.abortEditing()
        for field in [password, reenter, visiblePassword, visibleReenter] { field.stringValue = "" }
        revealed = sender.state == .on
        let newFirst = revealed ? visiblePassword : password
        let newSecond = revealed ? visibleReenter : reenter
        newFirst.stringValue = values.password
        newSecond.stringValue = values.confirmation
        // As upstream's UpdatePasswordControl: the field that repeats the
        // password is hidden while it is shown, and not compared then.
        password.isHidden = revealed
        reenter.isHidden = revealed
        visiblePassword.isHidden = !revealed
        visibleReenter.isHidden = true
        reenterLabel.isHidden = revealed
        if let focused { window?.makeFirstResponder(focused == 0 || revealed ? newFirst : newSecond) }
    }
}
