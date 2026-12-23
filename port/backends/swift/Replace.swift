import AppKit
import CZpfm
import Zpfm

struct ReplaceFile {
    let path: String
    let size: Int64
    let modified: String?

    fileprivate func withCFile<T>(_ body: (inout zpf_replace_file) throws -> T) throws -> T {
        try withEngineTexts([path, modified]) { text in
            var file = zpf_replace_file(path: text[0], size: size, modified: text[1])
            return try body(&file)
        }
    }
}

extension ReplaceFile {
    /// One side of a clash, as the engine describes it; the time as the
    /// core words it (zpf_replace_time), in UTC when View > Time > UTC is on,
    /// as the panes read it (zpf_panel_options); a preference that cannot be
    /// read is the panes' to say, its default shown here. A time the core
    /// cannot represent is unknown; its small buffer out of memory,
    /// fixed-size bookkeeping, ends 7zpfm at the fatal exit.
    init(path: String, size: Int64, seconds: Int64, known: Bool) {
        var options = ZpfPanelOptions()
        var failed: UnsafePointer<CChar>?
        _ = zpf_panel_options(zpfm_settings_get, &options, &failed)
        let shown =
            known
            ? sizedText { zpf_replace_time(seconds, options.time_utc, $0, $1) } : (text: "", result: ZPFM_OK)
        if shown.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        self.init(
            path: path, size: size,
            modified: shown.result == ZPFM_OK && !shown.text.isEmpty ? shown.text : nil)
    }
    init(path: UnsafePointer<CChar>?, size: Int64, seconds: Int64, known: Bool) {
        self.init(path: path.map { String(cString: $0) } ?? "", size: size, seconds: seconds, known: known)
    }
}

enum ReplaceError: Error, CustomStringConvertible {
    case core(Int32)
    var description: String {
        switch self {
        case .core(let code): L("Cannot prepare replace controls (%1).", resultText(Int64(code)))
        }
    }
}

/// Own one instance for each operation. Keep it on the main actor, reuse for
/// conflicts in that operation, and release it when the operation finishes.
@MainActor final class ReplaceController: NSWindowController, NSWindowDelegate {
    // The small owner keeps C cleanup independent of actor-isolated UI teardown.
    private final class Model {
        let handle: OpaquePointer
        init(extras: Bool, defaultNo: Bool) throws {
            var opened: OpaquePointer?
            let code = zpf_replace_open(
                Int64(ZPF_REPLACE_ABI_VERSION), extras ? 1 : 0, defaultNo ? 1 : 0, &opened)
            guard code == 0, let opened else { throw ReplaceError.core(code) }
            handle = opened
        }
        deinit { zpf_replace_close(handle) }
    }
    private let model: Model
    let prompts: [NSTextField]
    let files = [NSTextField(labelWithString: ""), NSTextField(labelWithString: "")]
    let icons = [NSImageView(), NSImageView()]
    private(set) var buttons: [NSButton] = []
    private(set) var actionRows: [NSStackView] = []
    private(set) var pending = false
    private var running = false
    let defaultAction: Int

    init(extraButtons: Bool = true, defaultNo: Bool = false) throws {
        model = try Model(extras: extraButtons, defaultNo: defaultNo)
        var info = zpf_replace_info()
        let code = zpf_replace_info_get(model.handle, &info)
        guard code == 0 else { throw ReplaceError.core(code) }
        defaultAction = Int(info.default_action)
        prompts = (0..<3).map {
            NSTextField(labelWithString: L(String(cString: zpf_replace_label(Int64($0)))))
        }
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 640, height: 390),
            styleMask: [.titled, .closable], backing: .buffered, defer: false)
        super.init(window: window)
        nativeSetWindowTitle(window, L(String(cString: zpf_replace_title())))
        window.isReleasedWhenClosed = false
        window.delegate = self
        let layout = NSStackView()
        layout.orientation = .vertical
        layout.alignment = .leading
        layout.spacing = 12
        layout.addArrangedSubview(prompts[0])
        layout.addArrangedSubview(prompts[1])
        for i in 0..<2 {
            if i == 1 { layout.addArrangedSubview(prompts[2]) }
            // Generic native file symbol: never inspect a supplied path or shell extension.
            icons[i].image = PaneIconRequest.generic(folder: false).image
            icons[i].imageScaling = .scaleProportionallyUpOrDown
            icons[i].widthAnchor.constraint(equalToConstant: 32).isActive = true
            icons[i].heightAnchor.constraint(equalToConstant: 32).isActive = true
            files[i].isSelectable = true
            files[i].maximumNumberOfLines = 0
            files[i].lineBreakMode = .byWordWrapping
            files[i].setAccessibilityLabel(i == 0 ? L("Existing file") : L("Incoming file"))
            let row = NSStackView(views: [icons[i], files[i]])
            row.alignment = .top
            row.spacing = 12
            layout.addArrangedSubview(row)
            row.widthAnchor.constraint(equalTo: layout.widthAnchor).isActive = true
        }
        for action in 0..<Int(ZPF_R_ACTION_COUNT) {
            let title = L(String(cString: zpf_replace_button(Int64(action)))).replacingOccurrences(
                of: "&", with: "")
            let button = NSButton(title: title, target: self, action: #selector(clicked(_:)))
            button.tag = action
            button.isEnabled = false
            button.isHidden = info.caps & Int64(ZPF_R_CAP_ALL) == 0 && [1, 2, 4].contains(action)
            button.keyEquivalent =
                action == defaultAction ? "\r" : action == Int(ZPF_R_CANCEL) ? "\u{1b}" : ""
            button.widthAnchor.constraint(greaterThanOrEqualToConstant: 128).isActive = true
            buttons.append(button)
        }
        let actions = NSStackView()
        actions.orientation = .vertical
        actions.spacing = 6
        for row in 0..<2 {
            let bar = NSStackView(views: Array(buttons[(row * 3)..<(row * 3 + 3)]))
            bar.spacing = 8
            bar.detachesHiddenViews = false
            actions.addArrangedSubview(bar)
            actionRows.append(bar)
        }
        let content = window.contentView!
        for view in [layout, actions] {
            view.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(view)
        }
        NSLayoutConstraint.activate([
            layout.topAnchor.constraint(equalTo: content.topAnchor, constant: 20),
            layout.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 20),
            layout.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -20),
            actions.topAnchor.constraint(greaterThanOrEqualTo: layout.bottomAnchor, constant: 20),
            actions.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -20),
            actions.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -16)
        ])
        window.initialFirstResponder = buttons[defaultAction]
    }
    required init?(coder: NSCoder) { fatalError("Use init(extraButtons:defaultNo:)") }

    var decision: Int64 {
        var value = Int64(ZPF_R_ABORT)
        _ = zpf_replace_decision(model.handle, &value)
        return value
    }
    @discardableResult func begin(existing: ReplaceFile, incoming: ReplaceFile) throws -> Int64 {
        var value = Int64(ZPF_R_ABORT)
        let lookup = NativeTextLookup()
        let code = try existing.withCFile { a in
            try incoming.withCFile { b in
                zpf_replace_begin_text(model.handle, &a, &b, &value, NativeTextLookup.callback, lookup.user)
            }
        }
        guard code == 0 else { throw ReplaceError.core(code) }
        for i in 0..<2 {
            files[i].stringValue = String(cString: zpf_replace_file_text(model.handle, Int64(i)))
        }
        pending = value == Int64(ZPF_R_ASK)
        for button in buttons { button.isEnabled = pending && !button.isHidden }
        window?.makeFirstResponder(buttons[defaultAction])
        return value
    }
    /// Show only pending conflicts; remembered policies return without a modal loop.
    func run() -> Int64 {
        guard pending, !running, let window else { return decision }
        running = true
        window.center()
        window.makeKeyAndOrderFront(nil)
        NSApp.runModal(for: window)
        running = false
        window.orderOut(nil)
        return decision
    }
    @objc private func clicked(_ sender: NSButton) { choose(sender.tag) }
    func choose(_ action: Int) {
        var value = Int64(ZPF_R_ABORT)
        guard zpf_replace_choose(model.handle, Int64(action), &value) == 0 else { return }
        pending = false
        for button in buttons { button.isEnabled = false }
        if running { NSApp.stopModal() }
        window?.orderOut(nil)
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        if pending { choose(Int(ZPF_R_CANCEL)) } else { sender.orderOut(nil) }
        return false
    }
}
