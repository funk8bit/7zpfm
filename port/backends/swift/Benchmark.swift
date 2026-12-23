import AppKit
import CZpfm
import Zpfm

// Single caller on the UI actor; only the C implementation owns a worker thread.
private final class BenchmarkHandle {
    let value: OpaquePointer
    init() throws {
        var result: OpaquePointer?
        let code = zpfm_benchmark_open(&result)
        guard code == ZPFM_OK, let result else {
            throw SettingsFailure(
                message: frontendText(
                    ZPF_FRONTEND_TEXT_BENCHMARK_START, L(String(cString: zpfm_strerror(code)))))
        }
        value = result
    }
    deinit { zpfm_benchmark_close(value) }
}

@MainActor final class BenchmarkWindow: NSWindow {
    var onCancel: (() -> Void)?
    override func cancelOperation(_ sender: Any?) { onCancel?() }
    override func keyDown(with event: NSEvent) {
        if event.keyCode == 53 {
            onCancel?()
            return
        }
        super.keyDown(with: event)
    }
}

@MainActor final class BenchmarkController: NSWindowController, NSWindowDelegate {
    let dictionary = NSPopUpButton(), threads = NSPopUpButton(), passes = NSPopUpButton()
    let restart = NSButton(title: L("Restart"), target: nil, action: nil)
    let stop = NSButton(title: L("Stop"), target: nil, action: nil)
    let cancel = NSButton(title: L("Cancel"), target: nil, action: nil)
    let help = NSButton(title: L("Help"), target: nil, action: nil)
    let memory = NSTextField(labelWithString: ""), error = NSTextField(wrappingLabelWithString: "")
    let elapsed = NSTextField(labelWithString: L("%1 s", "0")), finished = NSTextField(labelWithString: "0 /")
    let log = NSTextView()
    /// The threads beside the thread list, and the CPU, system and version lines.
    let hardware = NSTextField(labelWithString: "")
    private(set) var about: [NSTextField] = []
    private(set) var cells: [[NSTextField]] = []
    private(set) var totals: [NSTextField] = []
    private(set) var info = ZpfmBenchInfo()
    /// The run's states, the core's (zpf_benchmark_control).
    private var controller = ZpfBenchControl()
    /// The run's state as last read.
    var state: Int64 { controller.state }
    private var handle: BenchmarkHandle?
    private var timer: Timer?
    /// Whether run's modal loop is running, and the retry of a close that
    /// waits for another modal window (Help's) to end first.
    private var running = false
    private var deferredDismissal: Timer?
    /// Shows a failed run as upstream's message box does. Tests read it themselves.
    static var showFailure: @MainActor (String) -> Void = { message in
        let alert = NSAlert()
        alert.alertStyle = .critical
        alert.messageText = frontendText(ZPF_FRONTEND_TEXT_APP_TITLE)
        alert.informativeText = message
        alert.runModalDeclining()
    }
    // Tests forward to the real engine with a shorter workload; UI values/defaults are unchanged.
    // A dialog opened from the menu takes the shared one.
    static var sharedWorkload: (ZpfmBenchOptions) -> ZpfmBenchOptions = { $0 }
    var workload: (ZpfmBenchOptions) -> ZpfmBenchOptions = BenchmarkController.sharedWorkload
    var availableMemory: Int64?
    static let headings = [L("Size"), L("Speed"), L("CPU Usage"), L("Rating / Usage"), L("Rating")]
    /// A size as the dictionary list words it (zpf_benchmark_size_text).
    static func sizeText(_ n: Int64) -> String { coreText { zpf_benchmark_size_text(n, $0, $1, $2, $3) } }
    /// A Size cell as upstream's dialog shows it (zpf_benchmark_data_size_text).
    static func dataSizeText(_ n: Int64) -> String {
        coreText { zpf_benchmark_data_size_text(n, $0, $1, $2, $3) }
    }
    static func rating(_ n: Int64) -> String { coreText { zpf_benchmark_rating_text(n, $0, $1, $2, $3) } }
    init(benchmark: Void = ()) throws {
        let owned = try BenchmarkHandle()
        let window = BenchmarkWindow(
            contentRect: NSRect(x: 0, y: 0, width: 1040, height: 550),
            styleMask: [.titled, .closable, .resizable], backing: .buffered, defer: false)
        super.init(window: window)
        handle = owned
        let code = zpfm_benchmark_info(owned.value, &info)
        guard code == ZPFM_OK else {
            throw SettingsFailure(
                message: frontendText(
                    ZPF_FRONTEND_TEXT_BENCHMARK_START, L(String(cString: zpfm_strerror(code)))))
        }
        nativeSetWindowTitle(window, L("Benchmark"))
        window.isReleasedWhenClosed = false
        window.delegate = self
        window.onCancel = { [weak self] in self?.requestClose() }
        window.minSize = NSSize(width: 1040, height: 550)
        let left = NSStackView()
        left.orientation = .vertical
        left.alignment = .leading
        left.spacing = 12
        let config = NSGridView(views: [
            [NSTextField(labelWithString: L("Dictionary size:")), dictionary, memory, restart],
            [
                NSTextField(labelWithString: L("Number of CPU threads:")), threads,
                hardware, stop
            ]
        ])
        hardware.stringValue = coreText { zpf_benchmark_threads_text($0, $1, $2, $3) }
        config.columnSpacing = 12
        config.rowSpacing = 8
        left.addArrangedSubview(config)
        // Upstream's choices (zpf_benchmark_choice).
        for (list, popup) in [
            (ZPF_BENCH_LIST_DICTIONARY, dictionary), (ZPF_BENCH_LIST_THREADS, threads),
            (ZPF_BENCH_LIST_PASSES, passes)
        ] {
            var index: Int64 = 0
            while case let value = zpf_benchmark_choice(&info, list, index), value != 0 {
                add(value, to: popup, size: list == ZPF_BENCH_LIST_DICTIONARY)
                index += 1
            }
        }
        dictionary.selectItem(withTag: Int(info.defaults.dictionary))
        threads.selectItem(withTag: Int(info.defaults.threads))
        passes.selectItem(withTag: Int(info.defaults.passes))
        for (popup, name) in [
            (dictionary, L("Dictionary size")), (threads, L("Number of CPU threads")), (passes, L("Passes"))
        ] {
            popup.setAccessibilityLabel(name)
            popup.target = self
            popup.action = #selector(optionsChanged)
        }
        var rows: [[NSView]] = [
            [NSTextField(labelWithString: "")] + Self.headings.map { NSTextField(labelWithString: $0) }
        ]
        for direction in [L("Compressing"), L("Decompressing")] {
            rows.append(
                [NSTextField(labelWithString: direction)] + (0..<5).map { _ in NSGridCell.emptyContentView })
            for kind in [L("Current"), L("Resulting")] {
                let values = (0..<5).map { _ in NSTextField(labelWithString: "...") }
                for (index, field) in values.enumerated() {
                    field.alignment = .right
                    field.setAccessibilityLabel("\(direction) \(kind) \(Self.headings[index])")
                }
                cells.append(values)
                rows.append([NSTextField(labelWithString: kind)] + values)
            }
        }
        let grid = NSGridView(views: rows)
        grid.columnSpacing = 14
        grid.rowSpacing = 10
        left.addArrangedSubview(grid)
        error.textColor = .systemRed
        left.addArrangedSubview(error)
        totals = (0..<3).map { _ in NSTextField(labelWithString: "...") }
        let summary = NSGridView(views: [
            [
                NSTextField(labelWithString: L("Elapsed time:")), elapsed,
                NSTextField(labelWithString: L("Total Rating")), NSGridCell.emptyContentView,
                NSGridCell.emptyContentView
            ],
            [NSTextField(labelWithString: L("Passes:")), finished] + totals,
            [
                passes, NSGridCell.emptyContentView, NSGridCell.emptyContentView, NSGridCell.emptyContentView,
                NSGridCell.emptyContentView
            ]
        ])
        summary.columnSpacing = 16
        summary.rowSpacing = 8
        left.addArrangedSubview(summary)
        for value in [info.cpu, info.system, info.version] {
            let label = NSTextField(wrappingLabelWithString: value.map { String(cString: $0) } ?? "")
            label.isSelectable = true
            about.append(label)
            left.addArrangedSubview(label)
            label.widthAnchor.constraint(equalTo: left.widthAnchor).isActive = true
        }
        error.widthAnchor.constraint(equalTo: left.widthAnchor).isActive = true
        let buttons = NSStackView(views: [help, cancel])
        buttons.spacing = 12
        left.addArrangedSubview(buttons)
        for (button, action) in [
            (restart, #selector(requestRestart)), (stop, #selector(requestStop)),
            (cancel, #selector(requestClose)), (help, #selector(showHelp))
        ] {
            button.target = self
            button.action = action
        }
        restart.keyEquivalent = "\r"
        stop.isEnabled = false
        log.isEditable = false
        log.isSelectable = true
        log.isRichText = false
        log.font = .monospacedSystemFont(ofSize: 12, weight: .regular)
        log.setAccessibilityLabel(L("Frequency and pass log"))
        // As upstream's (SS_LEFTNOWORDWRAP): the lines do not wrap, so the
        // columns line up; a long line scrolls.
        let scroll = NSScrollView()
        scroll.documentView = log
        scroll.hasVerticalScroller = true
        scroll.hasHorizontalScroller = true
        log.isHorizontallyResizable = true
        log.maxSize = NSSize(width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        log.textContainer?.widthTracksTextView = false
        log.textContainer?.containerSize = NSSize(
            width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        scroll.widthAnchor.constraint(greaterThanOrEqualToConstant: 220).isActive = true
        let outer = NSStackView(views: [left, scroll])
        outer.orientation = .horizontal
        outer.alignment = .top
        outer.spacing = 20
        AboutController.install(outer, in: window)
        scroll.heightAnchor.constraint(equalTo: outer.heightAnchor).isActive = true
        window.setContentSize(
            NSSize(
                width: max(1040, outer.fittingSize.width + 40), height: max(550, left.fittingSize.height + 40)
            ))
        updateMemory()
    }
    required init?(coder: NSCoder) { fatalError("Use init()") }
    private func add(_ value: Int64, to popup: NSPopUpButton, size: Bool = false) {
        popup.addItem(withTitle: size ? Self.sizeText(value) : String(value))
        popup.lastItem!.tag = Int(value)
    }
    func options() -> ZpfmBenchOptions {
        var result = info.defaults
        result.dictionary = Int64(dictionary.selectedTag())
        result.threads = Int64(threads.selectedTag())
        result.passes = Int64(passes.selectedTag())
        return result
    }
    func updateMemory() {
        var value = options()
        let required = zpfm_benchmark_memory(&value)
        // Upstream's label, then the memory a run needs and the RAM when the
        // system gives it (zpf_benchmark_usage_text), isolated left to right
        // after right-to-left words, so its numbers keep their order.
        var usage =
            required < 0
            ? resultText(required)
            : coreText {
                zpf_benchmark_usage_text(required, info.ram_bytes, $0, $1, $2, $3)
            }
        if required >= 0 && NativeLocalisation.shared.isRightToLeft { usage = "\u{2066}\(usage)\u{2069}" }
        memory.stringValue = L("Memory usage:") + " " + usage
    }
    func begin() {
        guard timer == nil, handle != nil else { return }
        let timer = Timer(timeInterval: 0.1, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.poll() }
        }
        self.timer = timer
        RunLoop.main.add(timer, forMode: .common)
        RunLoop.main.add(timer, forMode: .modalPanel)
        event(ZPF_BENCH_EVENT_RESTART)
    }
    /// The run as the core runs it (zpf_benchmark_control): each event with
    /// the run as just read, then what the controller asks for.
    private func event(_ event: Int64, started: Int64 = ZPFM_OK) {
        guard let handle else { return }
        var snapshot = ZpfmBenchSnapshot()
        let lookup = NativeTextLookup()
        let read =
            event == ZPF_BENCH_EVENT_STARTED
            ? started
            : withExtendedLifetime(lookup) {
                zpf_benchmark_poll_text(handle.value, &snapshot, NativeTextLookup.callback, lookup.user)
            }
        var value = options()
        let code = zpf_benchmark_control(
            &controller, event, read, &snapshot, &value, availableMemory ?? info.ram_bytes)
        guard code == ZPFM_OK else {
            error.stringValue = resultText(code)
            return
        }
        if controller.stop_run != 0 { _ = zpfm_benchmark_stop(handle.value) }
        stop.isEnabled = controller.stop != 0
        error.stringValue = coreText { zpf_benchmark_control_text(&controller, $0, $1, $2, $3) }
        if controller.clear != 0 { results(nil) }
        if controller.show != 0 { results(snapshot) }
        if controller.box != 0 {
            Self.showFailure(error.stringValue)
            return self.event(ZPF_BENCH_EVENT_SHOWN)
        }
        if controller.start_run != 0 {
            value = workload(value)
            return self.event(ZPF_BENCH_EVENT_STARTED, started: zpfm_benchmark_start(handle.value, &value))
        }
        if controller.close != 0 { finishClose() }
    }
    @objc func optionsChanged() {
        updateMemory()
        requestRestart()
    }
    @objc func requestRestart() { event(ZPF_BENCH_EVENT_RESTART) }
    @objc func requestStop() { event(ZPF_BENCH_EVENT_STOP) }
    @objc func requestClose() {
        guard handle != nil else { return finishClose() }
        event(ZPF_BENCH_EVENT_CLOSE)
    }
    private func finishClose() {
        timer?.invalidate()
        timer = nil
        handle = nil  // Poll confirmed completion: close can join without waiting on a live workload.
        dismiss()
    }
    /// Hides the window and ends run's modal loop. stopModal ends the
    /// innermost loop, so while another modal window (Help's, opened while a
    /// cancelled run stopped) is up, the loop is ended once the benchmark's
    /// is innermost again, as ProgressController's dismissal waits.
    private func dismiss() {
        window?.orderOut(nil)
        guard running else { return }
        guard NSApp.modalWindow === window else {
            guard deferredDismissal == nil else { return }
            let retry = Timer(timeInterval: 0.02, repeats: false) { [weak self] _ in
                MainActor.assumeIsolated {
                    self?.deferredDismissal = nil
                    self?.dismiss()
                }
            }
            deferredDismissal = retry
            RunLoop.main.add(retry, forMode: .common)
            RunLoop.main.add(retry, forMode: .modalPanel)
            return
        }
        NSApp.stopModal()
    }
    func poll() { event(ZPF_BENCH_EVENT_POLL) }
    /// A run's results, or with none the "..." and the empty log and time a
    /// run starts with.
    private func results(_ shown: ZpfmBenchSnapshot?) {
        guard var snapshot = shown else {
            for row in cells {
                for cell in row { cell.stringValue = "..." }
            }
            for cell in totals { cell.stringValue = "..." }
            log.string = ""
            elapsed.stringValue = ""
            return
        }
        elapsed.stringValue = coreText { zpf_benchmark_elapsed_text(&snapshot, $0, $1, $2, $3) }
        finished.stringValue = "\(snapshot.passes) /"
        log.string = snapshot.log.map { String(cString: $0) } ?? ""
        let rows = [snapshot.current.0, snapshot.resulting.0, snapshot.current.1, snapshot.resulting.1]
        for (index, row) in rows.enumerated() {
            let values = [
                Self.dataSizeText(row.size), L("%1 KB/s", String(row.speed >> 10)), "\(row.usage)%",
                Self.rating(row.rating_per_usage), Self.rating(row.rating)
            ]
            for column in 0..<5 {
                cells[index][column].stringValue = row.samples == 0 ? "..." : values[column]
            }
        }
        let total = snapshot.total
        for (index, value) in [
            "\(total.usage)%", Self.rating(total.rating_per_usage), Self.rating(total.rating)
        ].enumerated() {
            totals[index].stringValue = total.samples == 0 ? "..." : value
        }
    }
    func run() {
        guard let window else { return }
        window.center()
        window.makeKeyAndOrderFront(nil)
        begin()
        running = true
        NSApp.runModal(for: window)
        running = false
        window.orderOut(nil)
    }
    override func cancelOperation(_ sender: Any?) { requestClose() }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        requestClose()
        return false
    }
    @objc func showHelp() {
        let alert = NSAlert()
        alert.messageText = L("Benchmark")
        // What both frontends say, built in and offline (zpf_help_text).
        alert.informativeText = HelpText.topic(ZPF_HELP_BENCHMARK)
        alert.addButton(withTitle: L("OK"))
        alert.runModalDeclining()
    }
}

extension BrowserController {
    @objc func showBenchmark() {
        guard Engine.capabilities & ZPFM_CAP_BENCHMARK != 0 else { return }
        do { try BenchmarkController().run() } catch {
            let alert = NSAlert()
            alert.messageText = L("Cannot open Benchmark")
            alert.informativeText = errorText(error)
            alert.runModalDeclining()
        }
    }
}
