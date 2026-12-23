import AppKit
import CZpfm
import Zpfm

/// Upstream's Link dialog over its core pieces (zpfm_link.h), at its plan's
/// dialog step (zpf_command_plan): Link gives the plan Link from as typed and
/// takes its steps while the dialog is open, the link made and a refusal said
/// over it, until the plan gives the dialog again or goes past it.
@MainActor final class LinkController: NSWindowController, NSWindowDelegate {
    let plan: CommandPlan
    let from = NSTextField(), target = NSTextField()
    /// A selected link's target as it stands (IDT_LINK_PATH_TO_CUR).
    let current = NSTextField(labelWithString: "")
    let hard = NSButton(radioButtonWithTitle: L("Hard Link"), target: nil, action: nil)
    let symbolic = NSButton(radioButtonWithTitle: L("Symbolic Link"), target: nil, action: nil)
    let create = NSButton(title: L("Link"), target: nil, action: nil)
    let cancel = NSButton(title: L("Cancel"), target: nil, action: nil)
    private(set) var lastResult: Int64?
    private var thrown: Error?
    /// The proposal's failure (out of memory): the dialog does not open.
    private(set) var failed: Int64 = ZPFM_OK
    /// Shows why a link was not made, as upstream's ShowError: a box over the
    /// dialog, which stays open. Tests answer it themselves.
    static var refuse: (_ title: String, _ message: String) -> Void = { title, message in
        let alert = NSAlert()
        alert.alertStyle = .critical
        alert.messageText = title
        alert.informativeText = message
        alert.runModalDeclining()
    }
    /// The dialog of plan's dialog step: for its item, the operated item's
    /// path, proposing the other panel's folder on disk (none with one panel
    /// or another not on disk).
    init(plan: CommandPlan) {
        self.plan = plan
        let item = plan.name, destination = plan.text.isEmpty ? nil : plan.text
        let window = ProgressWindow(
            contentRect: NSRect(x: 0, y: 0, width: 590, height: 300),
            styleMask: [.titled, .closable], backing: .buffered, defer: false)
        super.init(window: window)
        nativeSetWindowTitle(window, plan.title)
        window.isReleasedWhenClosed = false
        window.delegate = self
        window.onCancel = { [weak self] in self?.dismiss() }
        // What 7zFM's Link proposes for the item (zpf_link_proposal): a link is
        // opened to change it, anything else to make a new link to it.
        func proposed(_ field: Int64) -> String {
            let read =
                engineRead([item, destination]) { text in
                    coreTextResult { lookup, user, out, capacity in
                        zpf_link_proposal(text[0], text[1], field, lookup, user, out, capacity)
                    }
                }
            if read.result != ZPFM_OK && failed == ZPFM_OK { failed = read.result }
            return read.text
        }
        from.stringValue = proposed(ZPF_LINK_FROM)
        target.stringValue = proposed(ZPF_LINK_TO)
        current.stringValue = proposed(ZPF_LINK_CURRENT)
        current.lineBreakMode = .byTruncatingMiddle
        // The type 7zFM proposes (zpf_link_default_kind).
        let caps = zpf_link_caps()
        hard.isEnabled = caps & ZPF_LINK_CAP_HARD != 0
        symbolic.isEnabled = caps & ZPF_LINK_CAP_SYMBOLIC != 0
        hard.state = engineResult([item]) { zpf_link_default_kind($0[0]) } == ZPF_LINK_HARD ? .on : .off
        symbolic.state = symbolic.isEnabled && hard.state == .off ? .on : .off
        hard.target = self
        hard.action = #selector(chooseType(_:))
        symbolic.target = self
        symbolic.action = #selector(chooseType(_:))
        create.isEnabled = hard.state == .on || symbolic.state == .on
        create.target = self
        create.action = #selector(submit)
        create.keyEquivalent = "\r"
        cancel.target = self
        cancel.action = #selector(dismiss)
        cancel.keyEquivalent = "\u{1b}"
        var rows: [NSView] = []
        for (index, field) in [from, target].enumerated() {
            let label = index == 0 ? L("Link from:") : L("Link to:")
            field.setAccessibilityLabel(label)
            field.usesSingleLineMode = true
            field.cell?.isScrollable = true
            field.cell?.sendsActionOnEndEditing = false
            field.target = self
            field.action = #selector(submit)
            let browse = NSButton(title: "...", target: self, action: #selector(browse(_:)))
            browse.tag = index
            browse.setAccessibilityLabel(label)
            let row = NSStackView(views: [field, browse])
            row.spacing = 8
            rows += [NSTextField(labelWithString: label), row]
        }
        rows += [current, NSTextField(labelWithString: L("Link Type")), hard, symbolic]
        let buttons = NSStackView(views: [NSView(), cancel, create])
        buttons.spacing = 8
        rows.append(buttons)
        let stack = NSStackView(views: rows)
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 8
        stack.translatesAutoresizingMaskIntoConstraints = false
        let content = window.contentView!
        content.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 16),
            stack.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16),
            stack.topAnchor.constraint(equalTo: content.topAnchor, constant: 16),
            stack.bottomAnchor.constraint(lessThanOrEqualTo: content.bottomAnchor, constant: -16)
        ])
        for row in rows { row.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true }
        window.initialFirstResponder = from
    }
    required init?(coder: NSCoder) { fatalError("Use init(plan:)") }
    @objc func chooseType(_ sender: NSButton) {
        guard sender.isEnabled else { return }
        hard.state = sender === hard ? .on : .off
        symbolic.state = sender === symbolic ? .on : .off
    }
    @objc func browse(_ sender: NSButton) {
        let field = sender.tag == 0 ? from : target
        let panel = NSOpenPanel()
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        panel.allowsMultipleSelection = false
        panel.canCreateDirectories = true
        // Upstream's instruction, which an open panel shows as its message.
        panel.title = L("Specify a location for output folder")
        panel.message = L("Specify a location for output folder")
        if field.stringValue.hasPrefix("/") { panel.directoryURL = fileURL(field.stringValue) }
        if panel.runModal() == .OK, let path = panel.url.map({ storedPath($0.path) }) {
            field.stringValue = path.hasSuffix("/") ? path : path + "/"
        }
    }
    /// Link: the plan's steps while the dialog is open, until it gives the
    /// dialog again (an empty Link from, or after a refusal said over it,
    /// as upstream's ShowError) or goes past it, which closes the dialog.
    @objc func submit() {
        guard create.isEnabled, plan.step.kind == ZPF_PLAN_DIALOG else { return }
        window?.makeFirstResponder(nil)
        // Link from holding a NUL, which the core cannot take: the run says so.
        let typed = from.stringValue, refused = isEngineText(typed) ? ZPFM_OK : ZPFM_ERR_TEXT_NUL
        do {
            try plan.next(
                ZPF_PLAN_OK,
                refused == ZPFM_OK ? typed : typed.replacingOccurrences(of: "\0", with: "\u{FFFD}"))
            while plan.step.kind == ZPF_PLAN_RUN || plan.step.kind == ZPF_PLAN_QUESTION {
                if plan.step.kind == ZPF_PLAN_QUESTION {
                    Self.refuse(plan.title, plan.text)
                    try plan.next(ZPF_PLAN_OK)
                    continue
                }
                let code = refused != ZPFM_OK ? refused : execute(base: plan.path, from: plan.name)
                lastResult = code
                try plan.next(code)
            }
        } catch {
            // The plan is over (out of memory): run says why.
            thrown = error
            dismiss()
            return
        }
        if plan.step.kind != ZPF_PLAN_DIALOG { dismiss() }
    }
    /// True once a link was made; the plan is past its dialog either way.
    func run() throws -> Bool {
        // A proposal that could not be read ends the command and says why.
        guard failed == ZPFM_OK else {
            Self.refuse(frontendText(ZPF_FRONTEND_TEXT_APP_TITLE), resultText(failed))
            try plan.next(ZPF_PLAN_CANCEL)
            return false
        }
        window?.center()
        window?.makeKeyAndOrderFront(nil)
        from.selectText(nil)
        NSApp.runModal(for: window!)
        window?.orderOut(nil)
        if let thrown { throw thrown }
        // Cancel, Escape or the window closed: the plan ends.
        if plan.step.kind == ZPF_PLAN_DIALOG { try plan.next(ZPF_PLAN_CANCEL) }
        return lastResult == ZPFM_OK
    }
    /// The link made against base from Link from, as the plan's run names it,
    /// with the dialog's Link to and type (zpf_link_create_path).
    func execute(base: String, from: String) -> Int64 {
        engineResult([base, from, target.stringValue]) { text in
            zpf_link_create_path(
                text[0], text[1], text[2], hard.state == .on ? ZPF_LINK_HARD : ZPF_LINK_SYMBOLIC)
        }
    }
    @objc func dismiss() {
        NSApp.stopModal()
        window?.orderOut(nil)
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        dismiss()
        return false
    }
}

extension PaneController {
    /// The item Link acts on; the gate, the selection or its item that cannot
    /// be read throws.
    func linkSource() throws -> (directory: String, name: String)? {
        guard zpf_link_caps() != 0, try allowed("IDM_LINK"), let directory = try filesystemDirectory else {
            return nil
        }
        let selected = try selection(ZPFM_SEL_OPERATED)
        guard selected.count == 1, let row = try operatedRows(selected).first else { return nil }
        return (directory, row.name)
    }
}

extension BrowserController {
    /// Link as the core plans it (zpf_command_plan, upstream's LinkDialog.cpp):
    /// the dialog over the core's proposal for the item, open while the plan
    /// gives it again (an empty Link from, or a box over it saying why a link
    /// was not made), and the pane listed again once a link is made
    /// (DIVERGENCES.md).
    @objc func createLink() {
        do {
            let plan = try commandPlan("IDM_LINK", in: active)
            if plan.step.kind == ZPF_PLAN_DIALOG { _ = try LinkController(plan: plan).run() }
            try follow(plan) { plan in
                LinkController.refuse(plan.title, plan.text)
                return (ZPF_PLAN_OK, nil)
            }
        } catch {
            LinkController.refuse(frontendText(ZPF_FRONTEND_TEXT_APP_TITLE), errorText(error))
        }
    }
}
