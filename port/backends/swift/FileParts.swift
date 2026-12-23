import AppKit
import CZpfm
import Zpfm

/// A Split or Combine as its plan's run names it (zpf_command_plan): the
/// file, Split's volume sizes (nil combines) and the folder made.
struct FilePartsRequest: Sendable {
    let source: String
    let sizes: String?
    let destination: String
    func execute(callbacks: UnsafePointer<ZpfmUpdateCallbacks>?) -> (code: Int64, count: Int64, total: Int64)
    {
        var count: Int64 = 0, total: Int64 = 0
        let code = engineResult([source, sizes, destination]) { text in
            zpf_file_parts_run(text[0], text[1], text[2], callbacks, &count, &total)
        }
        return (code, count, total)
    }
}

/// Split File's and Combine Files' boxes in their plan's words: a reason in
/// upstream's message box, and the 100 volumes' question.
@MainActor enum FileParts {
    /// Shows a reason as upstream's message box does. Tests answer it themselves.
    static var refuse: (String, String) -> Void = { title, message in
        let alert = NSAlert()
        alert.alertStyle = .critical
        alert.messageText = title
        alert.informativeText = message
        alert.runModalDeclining()
    }
    /// Upstream's question for 100 volumes or more, titled and worded by the
    /// plan: Yes (the default), No, Cancel.
    static func volumesAlert(_ title: String, _ text: String) -> NSAlert {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = text
        alert.addButton(withTitle: L("Yes"))
        alert.addButton(withTitle: L("No"))
        alert.addButton(withTitle: L("Cancel")).keyEquivalent = "\u{1b}"
        return alert
    }
    /// The button that answered the question. Tests answer it themselves.
    static var confirmVolumes: (NSAlert) -> NSApplication.ModalResponse = { $0.runModal() }
}

@MainActor
final class FilePartsDestinationController: NSWindowController, NSWindowDelegate, NSComboBoxDelegate {
    /// A seam, nil until a test sets it: the result a choice's read fails
    /// with before the core is asked, nil to ask it.
    nonisolated(unsafe) static var choiceFailure: ((_ index: Int64) -> Int64?)?
    /// Upstream's volume sizes (zpf_volume_size_choice), read once for the
    /// process up to NOT_FOUND. They are fixed texts read as a dialog is
    /// made, outside any operation: out of memory ends 7zpfm at the fatal
    /// exit. Another failure, which the core's fixed table never gives, ends
    /// the list there, as GTK's and Qt's.
    static let presets: [String] = {
        var choices: [String] = []
        for index in Int64(0)... {
            let choice =
                choiceFailure?(index).map { (text: "", result: $0) }
                ?? coreTextResult { _, _, out, capacity in zpf_volume_size_choice(index, out, capacity) }
            if choice.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
            guard choice.result == ZPFM_OK else { break }
            choices.append(choice.text)
        }
        return choices
    }()
    let plan: CommandPlan
    let source: String, split: Bool
    let destination = NSTextField(), sizes = NSComboBox()
    /// Combine's information: its parts and their folder (IDT_COPY_INFO).
    let info = NSTextField(wrappingLabelWithString: "")
    let browse = NSButton(title: "...", target: nil, action: nil)
    let ok = NSButton(title: L("OK"), target: nil, action: nil)
    let cancel = NSButton(title: L("Cancel"), target: nil, action: nil)
    private var thrown: Error?
    /// The dialog of plan's dialog step: for its file, titled as the plan
    /// titles it and proposing its folder; Split's offers upstream's volume
    /// sizes, Combine's shows the plan's information.
    init(plan: CommandPlan) {
        self.plan = plan
        source = plan.name
        split = plan.step.flags & ZPF_PARTS_PLAN_SPLIT != 0
        let window = ProgressWindow(
            contentRect: NSRect(x: 0, y: 0, width: 560, height: 220),
            styleMask: [.titled, .closable], backing: .buffered, defer: false)
        super.init(window: window)
        nativeSetWindowTitle(window, plan.title)
        window.isReleasedWhenClosed = false
        window.delegate = self
        window.onCancel = { [weak self] in self?.dismiss() }
        destination.cell?.sendsActionOnEndEditing = false
        destination.target = self
        destination.action = #selector(submit)
        sizes.delegate = self
        destination.usesSingleLineMode = true
        destination.cell?.isScrollable = true
        destination.lineBreakMode = .byClipping
        destination.stringValue = plan.path
        destination.setAccessibilityLabel(split ? L("Split to") : L("Combine to"))
        sizes.addItems(withObjectValues: Self.presets)
        sizes.stringValue = Self.presets.first ?? ""
        sizes.isEditable = true
        sizes.setAccessibilityLabel(L("Split to volumes, bytes"))
        browse.target = self
        browse.action = #selector(chooseFolder)
        ok.target = self
        ok.action = #selector(submit)
        ok.keyEquivalent = "\r"
        cancel.target = self
        cancel.action = #selector(dismiss)
        cancel.keyEquivalent = "\u{1b}"
        let pathRow = NSStackView(views: [destination, browse])
        pathRow.spacing = 8
        destination.setContentHuggingPriority(.defaultLow, for: .horizontal)
        let buttons = NSStackView(views: [NSView(), cancel, ok])
        buttons.spacing = 8
        var rows: [NSView] = [
            NSTextField(labelWithString: split ? L("Split to:") : L("Combine to:")), pathRow
        ]
        if split {
            rows += [NSTextField(labelWithString: L("Split to volumes,  bytes:")), sizes]
        } else {
            // Combine shows upstream's information: the parts and their folder.
            info.stringValue = plan.text
            rows.append(info)
        }
        rows.append(buttons)
        let stack = NSStackView(views: rows)
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 10
        let content = window.contentView!
        stack.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 16),
            stack.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16),
            stack.topAnchor.constraint(equalTo: content.topAnchor, constant: 16),
            stack.bottomAnchor.constraint(lessThanOrEqualTo: content.bottomAnchor, constant: -16)
        ])
        for row in rows { row.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true }
        buttons.trailingAnchor.constraint(equalTo: stack.trailingAnchor).isActive = true
        window.initialFirstResponder = destination
    }
    required init?(coder: NSCoder) { fatalError("Use init(plan:)") }
    func control(_ control: NSControl, textView: NSTextView, doCommandBy commandSelector: Selector) -> Bool {
        guard control === sizes, commandSelector == #selector(NSResponder.insertNewline(_:)) else {
            return false
        }
        submit()
        return true
    }
    /// OK: the folder and Split's sizes as typed to the plan, an incorrect
    /// size said over the dialog, which stays open while the plan gives it
    /// again (upstream's OnOK); past it, the dialog closes.
    @objc func submit() {
        guard plan.step.kind == ZPF_PLAN_DIALOG, plan.step.what == ZPF_PARTS_PLAN_DIALOG else { return }
        let typed = destination.currentEditor()?.string ?? destination.stringValue
        let volumes = split ? sizes.currentEditor()?.string ?? sizes.stringValue : nil
        // A field holding a NUL, which the core cannot take, is refused over
        // the dialog, which stays open.
        guard isEngineText(typed), isEngineText(volumes ?? "") else {
            return FileParts.refuse(frontendText(ZPF_FRONTEND_TEXT_APP_TITLE), resultText(ZPFM_ERR_TEXT_NUL))
        }
        do {
            try plan.next(ZPF_PLAN_OK, typed)
            if plan.step.kind == ZPF_PLAN_DIALOG && plan.step.what == ZPF_PARTS_PLAN_SIZES {
                try plan.next(ZPF_PLAN_OK, volumes)
            }
            if plan.step.kind == ZPF_PLAN_QUESTION && plan.step.flags & ZPF_PARTS_PLAN_OVER != 0 {
                FileParts.refuse(plan.title, plan.text)
                try plan.next(ZPF_PLAN_OK)
            }
        } catch {
            // The plan is over (out of memory): run says why.
            thrown = error
        }
        if thrown != nil || plan.step.kind != ZPF_PLAN_DIALOG { dismiss() }
    }
    @objc func chooseFolder() {
        let panel = NSOpenPanel()
        // Upstream's instruction, which an open panel shows as its message.
        panel.title = L("Specify a location for output folder")
        panel.message = L("Specify a location for output folder")
        panel.canChooseDirectories = true
        panel.canChooseFiles = false
        panel.canCreateDirectories = true
        panel.allowsMultipleSelection = false
        panel.directoryURL = fileURL(destination.stringValue)
        if panel.runModal() == .OK, let path = panel.url.map({ storedPath($0.path) }) {
            destination.stringValue = path.hasSuffix("/") ? path : path + "/"
        }
    }
    /// Shows the dialog until the plan is past it; Cancel, Escape or the
    /// window closed end the plan.
    func run() throws {
        window!.center()
        window!.makeKeyAndOrderFront(nil)
        destination.selectText(nil)
        NSApp.runModal(for: window!)
        window!.orderOut(nil)
        if let thrown { throw thrown }
        if plan.step.kind == ZPF_PLAN_DIALOG { try plan.next(ZPF_PLAN_CANCEL) }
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

/// Its window counts the volumes or parts, as upstream's, and the sizes; the
/// messages are listed once the operation ends.
private final class FilePartsWorker: OperationWorker {
    init(_ owner: FilePartsController) { super.init(owner.progress, lists: false) }
    override func event(_ kind: Int64, _ path: String, _ code: Int64) -> Int64 {
        // Each volume or part as the item, as upstream's window shows it.
        if let answer = note(kind, path, code) { return answer }
        return progress()
    }
    func execute(_ request: FilePartsRequest) -> (code: Int64, count: Int64, total: Int64) {
        var cb = callbacks()
        return request.execute(callbacks: &cb)
    }
}

@MainActor final class FilePartsController {
    let request: FilePartsRequest
    nonisolated let progress: ProgressController
    private(set) var result: Int64?
    private(set) var count: Int64 = 0, total: Int64 = 0
    private var started = false
    /// title is the file a split's window names, as its plan's run gives it.
    init(request: FilePartsRequest, title: String = "") throws {
        self.request = request
        // As upstream's (PanelSplitFile.cpp): no compressed size or ratio
        // (zpf_operation_title_text), and a split's title names the file.
        progress = try ProgressController(
            titled: request.sizes == nil ? ZPF_OPERATION_COMBINE : ZPF_OPERATION_SPLIT)
        if !title.isEmpty { progress.events.take(ZPFM_UPDATE_ARCHIVE, title, ZPFM_OK) }
    }
    func start() {
        guard !started else { return }
        started = true
        let request = request, schedule = progress.scheduling
        let started = startWorkerThread { [self] in
            let worker = FilePartsWorker(self)
            let result: (code: Int64, count: Int64, total: Int64)
            do { result = try schedule.withWorker { worker.execute(request) } } catch {
                result = (resultCode(error), 0, 0)
                worker.failures.list(errorText(error), failing: result.code, in: &worker.diagnostics)
            }
            let lines = worker.diagnostics, failures = worker.failures
            DispatchQueue.main.async { [self] in
                count = result.count
                total = result.total
                progress.addMessages(lines)
                if let line = failures.resultLine(result.code) { progress.addMessage(line) }
                self.result = progress.outcome(result.code)
                progress.finish()
            }
        }
        // A worker that cannot start ends the operation with its reason, once.
        if started != ZPFM_OK {
            progress.failToStart(started)
            result = progress.outcome(started)
        }
    }
    func run() {
        start()
        progress.run()
    }
}

extension BrowserController {
    /// Split File and Combine Files as the core plans them (zpf_command_plan,
    /// upstream's PanelSplitFile.cpp): the dialog over the plan's proposal,
    /// the boxes that end the command, a folder off disk's and a selection
    /// other than one file's too, the 100 volumes' question, the run, whose
    /// failure names its file, and the pane listed again once its window is
    /// acknowledged, partial output included.
    @objc func fileParts(_ sender: NSMenuItem) {
        let pane = active, split = sender.tag == 0
        do {
            // The gate, the selection or its item that cannot be read is said
            // below; a refusal is the plan's, which says what upstream says.
            _ = try pane.filePartsSource(split: split)
            let plan = try commandPlan(split ? "IDM_SPLIT" : "IDM_COMBINE", in: pane)
            if plan.step.kind == ZPF_PLAN_DIALOG { try FilePartsDestinationController(plan: plan).run() }
            try follow(plan) { plan in
                if plan.step.kind == ZPF_PLAN_RUN {
                    let request = FilePartsRequest(
                        source: plan.name,
                        sizes: plan.step.flags & ZPF_PARTS_PLAN_SPLIT != 0 ? plan.text : nil,
                        destination: plan.path)
                    let controller = try FilePartsController(request: request, title: plan.title)
                    controller.run()
                    return (controller.result ?? ZPFM_ERR_INTERNAL, nil)
                }
                if plan.step.what == ZPF_PLAN_ASK_YES_NO_CANCEL {
                    let answer = FileParts.confirmVolumes(FileParts.volumesAlert(plan.title, plan.text))
                    return (
                        answer == .alertFirstButtonReturn
                            ? ZPF_PLAN_YES
                            : answer == .alertSecondButtonReturn ? ZPF_PLAN_NO : ZPF_PLAN_CANCEL, nil
                    )
                }
                FileParts.refuse(plan.title, plan.text)
                return (ZPF_PLAN_OK, nil)
            }
        } catch {
            FileParts.refuse(frontendText(ZPF_FRONTEND_TEXT_APP_TITLE), errorText(error))
        }
    }
}
