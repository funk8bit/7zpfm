import AppKit
import CZpfm
import Zpfm

/// What the run takes from the Options dialog, as the model gives it at OK
/// (zpf_compress_advanced): the times, the links and the access time, and
/// whether links are stored as links rather than followed.
struct CompressionAdvanced: Sendable, Equatable {
    var hardLinks: Int64 = 0, preserveATime: Int64 = 0, latestArchiveTime: Int64 = 0
    var mtime: Int64 = 0, atime: Int64 = 0, ctime: Int64 = 0, precision: Int64 = 0
    var storeLinks = false

    init() {}
    init(model: CompressionModel) throws {
        var value = ZpfArchiveAdvanced()
        value.abi_version = 1
        value.struct_size = Int64(MemoryLayout<ZpfArchiveAdvanced>.size)
        storeLinks = try model.advanced(into: &value)
        hardLinks = value.hard_links
        preserveATime = value.preserve_atime
        latestArchiveTime = value.latest_archive_time
        mtime = value.mtime
        atime = value.atime
        ctime = value.ctime
        precision = value.time_precision
    }
    func project(into value: inout ZpfArchiveAdvanced) {
        value.hard_links = hardLinks
        value.preserve_atime = preserveATime
        value.latest_archive_time = latestArchiveTime
        value.mtime = mtime
        value.atime = atime
        value.ctime = ctime
        value.time_precision = precision
    }
}

/// The Options dialog, as upstream's COptionsDialog: what it shows and each
/// click are the core's (zpf_compress_options_view, zpf_compress_options_edit);
/// its OK gives the model the choices, which the Add dialog's OK saves.
@MainActor final class CompressionAdvancedController: NSWindowController, NSWindowDelegate {
    /// The dialog's controls by ZPF_OPT_*: check boxes, and for the precision
    /// its row (the pop-up is precision).
    private(set) var controls: [NSView] = []
    let precision = NSPopUpButton()
    let info = NSTextField(labelWithString: "")
    let ntfs = NSBox(), time = NSBox()
    let ok = NSButton(title: L("OK"), target: nil, action: nil)
    let cancel = NSButton(title: L("Cancel"), target: nil, action: nil)
    let help = NSButton(title: L("Help"), target: nil, action: nil)
    private let model: CompressionModel
    private var edited: ZpfCompressOptions
    private var modal = false
    private(set) var accepted = false

    init(model: CompressionModel) throws {
        self.model = model
        edited = try model.options()
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 420, height: 440),
            styleMask: [.titled, .closable], backing: .buffered, defer: false)
        super.init(window: window)
        nativeSetWindowTitle(window, LD("Options"))
        window.delegate = self
        window.isReleasedWhenClosed = false
        func check(_ title: String, reason: String? = nil) -> NSButton {
            let box = NSButton(checkboxWithTitle: title, target: nil, action: nil)
            box.toolTip = reason
            return box
        }
        let precisionRow = NSStackView(views: [
            NSTextField(labelWithString: LD("Timestamp precision:")), precision
        ])
        precisionRow.spacing = 8
        controls = [
            check(LD("Store symbolic links")), check(LD("Store hard links")),
            check(
                LD("Store alternate data streams"),
                reason: L("Windows alternate data streams are unavailable on macOS.")),
            check(
                LD("Store file security"),
                reason: L(
                    "Security descriptors and POSIX ACL preservation are unavailable. Basic mode bits are stored where supported."
                )),
            check(":"), precisionRow,
            check(":"), check(LD("Store modification time")),
            check(":"), check(LD("Store creation time")),
            check(":"), check(LD("Store last access time")),
            check(":"), check(LD("Set archive time to latest file time")),
            check(
                LD("Do not change source files last access time"),
                reason: L("macOS has no option to read a file without updating its last access time."))
        ]
        for (index, control) in controls.enumerated() {
            guard let box = control as? NSButton else { continue }
            box.tag = index
            box.target = self
            box.action = #selector(clicked(_:))
        }
        precision.target = self
        precision.action = #selector(precisionChosen)
        precision.setAccessibilityLabel(LD("Timestamp precision:"))
        ntfs.title = LD("NTFS")
        let links = NSStackView(views: Array(controls[0..<4]))
        links.orientation = .vertical
        links.alignment = .leading
        ntfs.hold(links)
        time.title = LD("Time")
        // Each time: its set box (":") and its value, as upstream's rows; a
        // hidden set box keeps its place.
        var rows: [NSView] = []
        for set in stride(from: Int(ZPF_OPT_PRECISION_SET), through: Int(ZPF_OPT_LATEST_SET), by: 2) {
            let row = NSStackView(views: [controls[set], controls[set + 1]])
            row.detachesHiddenViews = false
            row.spacing = 4
            rows.append(row)
        }
        let times = NSStackView(views: rows)
        times.orientation = .vertical
        times.alignment = .leading
        time.hold(times)
        // The precisions the format lists, in upstream's words.
        let view = try model.optionsView(edited)
        for value in view.precisions {
            precision.addItem(withTitle: try CompressionModel.precisionText(value))
            precision.lastItem!.tag = Int(value)
        }
        info.stringValue = try model.optionsInfo
        ok.target = self
        ok.action = #selector(accept)
        ok.keyEquivalent = "\r"
        cancel.target = self
        cancel.action = #selector(close)
        cancel.keyEquivalent = "\u{1b}"
        help.target = self
        help.action = #selector(showHelp)
        let stack = NSStackView(views: [
            ntfs, info, time, controls[Int(ZPF_OPT_PRESERVE_ATIME)], NSStackView(views: [ok, cancel, help])
        ])
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 12
        let content = window.contentView!
        content.addSubview(stack)
        stack.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 20),
            stack.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -20),
            stack.topAnchor.constraint(equalTo: content.topAnchor, constant: 20),
            stack.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -20),
            ntfs.widthAnchor.constraint(equalTo: stack.widthAnchor),
            time.widthAnchor.constraint(equalTo: stack.widthAnchor)
        ])
        try show()
        window.setContentSize(content.fittingSize)
        window.center()
    }
    required init?(coder: NSCoder) { fatalError("Use init") }
    /// What the dialog shows for the choices as they are now.
    func show() throws {
        let view = try model.optionsView(edited)
        for (index, control) in controls.enumerated() {
            let id = Int32(index)
            control.isHidden = !view.shows(id)
            if let box = control as? NSButton {
                box.isEnabled = view.enables(id)
                box.state = view.checks(id) ? .on : .off
            }
        }
        precision.isEnabled = view.enables(Int32(ZPF_OPT_PRECISION))
        if precision.numberOfItems > view.precisionSelected {
            precision.selectItem(at: view.precisionSelected)
        }
        ntfs.isHidden = !(0..<4).contains { view.shows(Int32($0)) }
    }
    /// A click as the core takes it, then the dialog shown again.
    func edit(_ control: Int32, _ value: Int64) {
        do {
            try model.editOptions(&edited, control: control, value: value)
            try show()
        } catch {
            presentError(error)
        }
    }
    @objc func clicked(_ sender: NSButton) { edit(Int32(sender.tag), sender.state == .on ? 1 : 0) }
    @objc func precisionChosen() { edit(Int32(ZPF_OPT_PRECISION), Int64(precision.selectedTag())) }
    @objc func showHelp() {
        let alert = NSAlert()
        alert.messageText = L("Compression Options Help")
        // What both frontends say, built in and offline (zpf_help_text).
        alert.informativeText = HelpText.topic(ZPF_HELP_ADD_OPTIONS)
        alert.addButton(withTitle: L("OK"))
        alert.runModalDeclining()
    }
    @objc func accept() {
        do {
            try model.setOptions(edited)
        } catch {
            presentError(error)
            return
        }
        accepted = true
        close()
    }
    override func close() {
        if modal {
            NSApp.stopModal()
            modal = false
        }
        super.close()
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        close()
        return false
    }
    /// Shows the dialog modally; true when OK gave the model its choices.
    func run() -> Bool {
        accepted = false
        modal = true
        window!.makeKeyAndOrderFront(nil)
        NSApp.runModal(for: window!)
        return accepted
    }
}

extension NSBox {
    /// Holds content inside the box, the box as tall as what it holds: its
    /// title band and margins (borderRect, right at any frame) around the
    /// content and 8 points on each side. A view given as contentView keeps
    /// its own frame instead, and the box does not grow to it, nor does it
    /// when the content is only pinned to the content view, whose frame the
    /// box sets only once laid out: the fitted size comes out short, and the
    /// rows spill over the views below.
    func hold(_ content: NSView) {
        let inside = contentView!
        content.translatesAutoresizingMaskIntoConstraints = false
        inside.addSubview(content)
        if frame.isEmpty { frame = NSRect(x: 0, y: 0, width: 200, height: 200) }
        let band = frame.height - borderRect.height, margin = contentViewMargins
        NSLayoutConstraint.activate([
            content.leadingAnchor.constraint(equalTo: inside.leadingAnchor, constant: 8),
            content.topAnchor.constraint(equalTo: inside.topAnchor, constant: 8),
            heightAnchor.constraint(equalTo: content.heightAnchor, constant: band + 2 * margin.height + 16),
            widthAnchor.constraint(greaterThanOrEqualTo: content.widthAnchor, constant: 2 * margin.width + 16)
        ])
    }
}

extension CompressionController {
    /// The summary beside Options: the model's choices for the format shown.
    /// Out of memory ends 7zpfm in the model; any other failure is said.
    func refreshAdvanced() {
        do {
            optionsSummary.stringValue = try choices.model.optionsSummary
        } catch {
            optionsSummary.stringValue = ""
            notice.stringValue = L("Cannot prepare compression: %1", errorText(error))
        }
    }
    @objc func editAdvanced() {
        guard advanced.isEnabled else { return }
        do {
            let dialog = try CompressionAdvancedController(model: choices.model)
            advancedController = dialog
            defer { advancedController = nil }
            _ = dialog.run()
        } catch {
            window?.presentError(error)
        }
        refreshAdvanced()
    }
}
