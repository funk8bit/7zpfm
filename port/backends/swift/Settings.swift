import AppKit
import CZpfm
import Zpfm

// Keep a ratio independent of transient single-pane and window layout changes.
@MainActor final class NativeSplitView: NSSplitView, NSSplitViewDelegate {
    var fraction = 0.5
    var preservingFraction = false
    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        delegate = self
    }
    required init?(coder: NSCoder) { fatalError("Use init(frame:)") }
    // AppKit also posts resize notifications after resizeSubviews returns and
    // during Auto Layout. Those rounded/intermediate frames are not divider drags.
    override func setFrameSize(_ newSize: NSSize) {
        let previous = preservingFraction
        preservingFraction = true
        defer { preservingFraction = previous }
        super.setFrameSize(newSize)
    }
    override func layout() {
        let previous = preservingFraction
        preservingFraction = true
        defer { preservingFraction = previous }
        super.layout()
    }
    override func setPosition(_ position: CGFloat, ofDividerAt dividerIndex: Int) {
        if !preservingFraction, dividerIndex == 0, bounds.width > dividerThickness {
            fraction = min(1, max(0, position / (bounds.width - dividerThickness)))
        }
        super.setPosition(position, ofDividerAt: dividerIndex)
    }
    func applyFraction() {
        guard arrangedSubviews.count == 2, bounds.width > dividerThickness else { return }
        let previous = preservingFraction
        preservingFraction = true
        setPosition((bounds.width - dividerThickness) * fraction, ofDividerAt: 0)
        preservingFraction = previous
    }
    override func resizeSubviews(withOldSize oldSize: NSSize) {
        let previous = preservingFraction
        preservingFraction = true
        super.resizeSubviews(withOldSize: oldSize)
        applyFraction()
        preservingFraction = previous
    }
    func splitViewDidResizeSubviews(_ notification: Notification) {
        guard !preservingFraction, arrangedSubviews.count == 2,
            bounds.width > dividerThickness
        else { return }
        fraction = min(1, max(0, arrangedSubviews[0].frame.width / (bounds.width - dividerThickness)))
    }
}

/// The column a pane is sorted by and its direction (zpf_view_sort_state).
struct NativeSort: Equatable {
    var column: Int64 = ZPF_META_Name
    var ascending = true
}

enum NativeColumnWidth {
    static let minimum = 40.0
    static let maximum = 10_000.0
}

struct SettingsFailure: Error, CustomStringConvertible {
    let message: String
    var description: String { message }
}
/// The path 7zpfm is opened with, handled as upstream's file manager handles
/// the path it starts with (zpfm_navigation.h).
@MainActor enum NativeStart {
    /// The absolute form of a path relative to the working directory.
    nonisolated static func absolute(_ path: String) -> String? {
        let base = FileManager.default.currentDirectoryPath
        let absolute = try? withEngineTexts([base, path]) { text in
            sizedText { zpf_navigation_absolute(text[0], text[1], $0, $1) }
        }
        guard let absolute, absolute.result == ZPFM_OK, !absolute.text.isEmpty else { return nil }
        return absolute.text
    }
    /// Upstream's message for a path that did not open, in the core's words
    /// (zpf_navigation_failure_text); nil after a cancel, when upstream says
    /// nothing.
    static func failure(_ path: String, _ error: Error, prompts: Int) -> String? {
        let code: Int64
        // Why the file did not open as an archive, added as upstream's FM.cpp adds it.
        var openErrors = ""
        if let failure = error as? EngineError {
            code = failure.code
            openErrors = failure.openErrors
        } else if (error as? SettingsFailure)?.message == NavigationController.cancelled.message {
            code = ZPFM_ERR_ABORTED
        } else {
            return frontendText(ZPF_FRONTEND_TEXT_OPEN, path, errorText(error))
        }
        let message = failureText(path, code, prompts: prompts, openErrors: openErrors)
        return message.isEmpty ? nil : message
    }
    static func failureText(_ path: String, _ code: Int64, prompts: Int, openErrors: String = "") -> String {
        engineWords([path, openErrors]) { text in
            coreText { zpf_navigation_failure_text(code, Int64(prompts), text[0], text[1], $0, $1, $2, $3) }
        }
    }
    static func alert(_ message: String) {
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = message
        alert.addButton(withTitle: L("OK"))
        alert.runModalDeclining()
    }
    /// A box with its title and text, as upstream's error message box.
    static func error(_ title: String, _ text: String) {
        let alert = NSAlert()
        alert.alertStyle = .critical
        alert.messageText = title
        alert.informativeText = text
        alert.addButton(withTitle: L("OK"))
        alert.runModalDeclining()
    }
}
/// The start as the core plans it (ZPF_START, zpfm_command_plan.h): which
/// folder each pane opens and how, what a folder that does not open gives way
/// to, and what is said in which order. A path 7zpfm was opened with that does
/// not open leaves it open, the pane at the folder holding it, as macOS
/// applications stay open (ZPF_START_STAY_OPEN, DIVERGENCES.md).
final class NativeStartPlan {
    private var plan: OpaquePointer?
    private var step = ZpfPlanStep()
    private let lookup = NativeTextLookup()
    /// active is the pane that was active (ZpfmLayout), which takes launch,
    /// the path 7zpfm was opened with; layout is the layout's read.
    init(active: Int, twoPanels: Bool, launch: String?, layout: Int64) throws {
        let path = launch.map { NativeStart.absolute($0) ?? $0 }
        var made: OpaquePointer?
        let result = try withEngineTexts(["ZPF_START", path]) { text in
            var input = ZpfPlanInput(
                panel: Int64(active), folder: nil, other: nil,
                flags: ZPF_START_STAY_OPEN | (twoPanels ? ZPF_START_TWO_PANELS : 0), argument: text[1],
                get: zpfm_settings_get, result: layout, items: nil, count: 0)
            return zpf_command_plan(text[0], &input, NativeTextLookup.callback, lookup.user, &made, &step)
        }
        plan = made
        if result != ZPFM_OK { throw EngineError(code: result) }
    }
    deinit { zpf_command_plan_free(plan) }
    /// Whether 7zpfm is to end, its window not shown.
    var ends: Bool { step.kind == ZPF_PLAN_DONE && step.flags & ZPF_START_EXIT != 0 }
    /// The steps until the window shows: each pane opened as the plan says,
    /// what the status line says to say, a box to tell.
    @MainActor func open(
        _ panes: [PaneController], say: (String) -> Void, tell: @MainActor (String) -> Void
    ) {
        while plan != nil, step.kind != ZPF_PLAN_DONE,
            !(step.kind == ZPF_PLAN_RUN && step.what == ZPF_START_SHOW)
        {
            var result = ZPFM_OK
            var told = ""
            let text = String(cString: step.text)
            if step.kind == ZPF_PLAN_QUESTION {
                tell(text)
            } else if step.what == ZPF_START_SAY {
                say(text)
            } else if step.what == ZPF_START_OPEN, panes.indices.contains(Int(step.panel)) {
                let pane = panes[Int(step.panel)]
                if step.flags & ZPF_START_HIDDEN != 0 { pane.setShown(false) }
                let path = String(cString: step.path)
                do {
                    try pane.navigateChecked(path, reach: step.flags & ZPF_START_REACH)
                } catch {
                    let code = (error as? EngineError)?.code ?? ZPFM_ERR_INTERNAL
                    result = code < 0 ? code : ZPFM_ERR_INTERNAL
                    told = NativeStart.failure(path, error, prompts: pane.navigationPrompts) ?? ""
                }
            }
            advance(result, told, tell: tell)
        }
    }
    /// The rest once the window shows.
    @MainActor func finish(say: (String) -> Void, tell: @MainActor (String) -> Void) {
        guard plan != nil, step.kind == ZPF_PLAN_RUN, step.what == ZPF_START_SHOW else { return }
        advance(ZPFM_OK, "", tell: tell)
        open([], say: say, tell: tell)
    }
    /// The step after this one ended with result; a plan that cannot go on
    /// (out of memory) says why, and is over.
    @MainActor private func advance(_ result: Int64, _ told: String, tell: @MainActor (String) -> Void) {
        let next = engineResult([told]) {
            zpf_command_plan_next(plan, result, $0[0], NativeTextLookup.callback, lookup.user, &step)
        }
        if next != ZPFM_OK {
            tell(resultText(next))
            step = ZpfPlanStep()
        }
    }
}
/// A system error (an errno value) in the user's language, in the engine's
/// words, as upstream gives the system's message; the system's own text when
/// the engine gives none. Its words are small and fixed: out of memory
/// wording them, the lookup's copy included, ends 7zpfm at the fatal exit
/// (outOfMemoryExit), as Qt's zpfSystemError throws std::bad_alloc.
func systemErrorText(_ error: Int32) -> String {
    let read = coreTextResult { zpf_system_error_text(Int64(error), $0, $1, $2, $3) }
    if read.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
    return read.result == ZPFM_OK && !read.text.isEmpty ? read.text : String(cString: strerror(error))
}

@MainActor extension BrowserController {
    func applyPanelPreference(_ key: String, _ value: OptionValue) {
        guard case let .number(_, number) = value else { return }
        for pane in panes {
            if key == "FM/AlternativeSelection" {
                pane.table.cancelPendingOpen()
                pane.table.alternativeSelection = number != 0 && OptionsMemoryPage.focusAvailable
                do { try pane.syncSelection() } catch {
                    pane.showError(L("Cannot update selection: %1", errorText(error)))
                }
            } else if key == "FM/ShowDots" {
                pane.showDots = number != 0
            } else if key == "FM/ShowRealFileIcons" {
                pane.realIcons = number != 0
            } else if key == "FM/FullRow" {
                pane.table.cancelPendingOpen()
                pane.table.fullRow = number != 0
            } else if key == "FM/ShowGrid" {
                pane.table.gridStyleMask =
                    number != 0 ? [.solidHorizontalGridLineMask, .solidVerticalGridLineMask] : []
            } else if key == "FM/SingleClick" {
                pane.table.cancelPendingOpen()
                pane.table.singleClick = number != 0
            }
        }
    }
    /// The panels' preferences in one read (zpf_panel_options): each pane
    /// takes them, and says in its status line when one cannot be read.
    func reloadPanelPreferences() {
        var options = ZpfPanelOptions()
        var failed: UnsafePointer<CChar>?
        let result = zpf_panel_options(zpfm_settings_get, &options, &failed)
        let warning =
            result == ZPFM_OK
            ? ""
            : coreText {
                zpf_settings_failure_text(ZPF_SETTINGS_FAILED_PANEL, failed, result, $0, $1, $2, $3)
            }
        for (key, number) in [
            ("FM/AlternativeSelection", options.alternative), ("FM/ShowDots", options.show_dots),
            ("FM/ShowRealFileIcons", options.real_icons), ("FM/FullRow", options.full_row),
            ("FM/ShowGrid", options.show_grid), ("FM/SingleClick", options.single_click)
        ] {
            applyPanelPreference(key, .number(ZPFM_SETTING_BOOL, number))
        }
        for pane in panes {
            pane.settingsWarning = warning
            if !warning.isEmpty { pane.showError(warning) }
            pane.timePrecision = Int(options.time_precision)
            pane.timeUTC = options.time_utc != 0
            do { try pane.reloadDisplay() } catch {
                pane.showError(frontendText(ZPF_FRONTEND_TEXT_UPDATE_DISPLAY, errorText(error)))
            }
        }
    }
    /// The session as 7zpfm closed it, as upstream's file manager restores
    /// it (FM.cpp, App.cpp): the window and panes (zpfm_layout_load), the
    /// toolbars and list modes, then the folders as the core's start plans
    /// them (NativeStartPlan). Returns the plan at the window's showing, for
    /// what is said once it shows (finish); nil when it could not be made.
    @discardableResult func restore(launchPath: String? = nil) -> NativeStartPlan? {
        _ = view
        // A value that cannot be read is the default, and said once the panes
        // show (out of memory among the reasons).
        var warnings: [String] = []
        func failed(_ key: String, _ result: Int64) -> [String] {
            guard result != ZPFM_OK else { return [] }
            // None while the settings file cannot be read: the startup warning says it.
            let text =
                engineWords(key) { key in
                    coreText {
                        zpf_settings_failure_text(ZPF_SETTINGS_FAILED_PANEL, key, result, $0, $1, $2, $3)
                    }
                }
            return text.isEmpty ? [] : [text]
        }
        var bars = ZpfToolbars(archive: 1, standard: 1, large: 0, text: 1)
        warnings += failed("FM/Toolbars", zpf_toolbars_load(zpfm_settings_get, &bars))
        toolbarSettings = bars
        updateToolbar()
        var layout = ZpfmLayout()
        layout.panels = 1
        let layoutRead = zpfm_layout_load(&layout)
        applyLayout(twoPanels: layout.panels == 2, current: Int(layout.current))
        // The panes' own settings are said after the layout's, which the
        // start says first.
        var modes = [ZPF_LIST_MODE_DETAILS, ZPF_LIST_MODE_DETAILS]
        var own = failed(
            "FM/ListMode",
            modes.withUnsafeMutableBufferPointer { zpf_list_modes_load(zpfm_settings_get, $0.baseAddress) })
        // Each pane's Flat View setting for archives (upstream's
        // FlatViewArc0 and FlatViewArc1); the disk setting starts off.
        var flat = [ZpfFlatView(), ZpfFlatView()]
        var flatKey: UnsafePointer<CChar>?
        let flatRead = flat.withUnsafeMutableBufferPointer {
            zpf_flat_view_load(zpfm_settings_get, $0.baseAddress, &flatKey)
        }
        // The Flat View's is said only when the list modes' is not, as Qt's
        // and GTK's status lines.
        if own.isEmpty {
            own = failed(flatKey.map { String(cString: $0) } ?? "FM/FlatViewArc0", flatRead)
        }
        for index in panes.indices where index < flat.count {
            panes[index].flatSettings.archive = flat[index].archive != 0
        }
        for (index, pane) in panes.enumerated() {
            pane.setListMode(NativeListMode(rawValue: Int(modes[index])) ?? .details)
        }
        var start: NativeStartPlan?
        do {
            start = try NativeStartPlan(
                active: activeIndex, twoPanels: twoPanels, launch: launchPath, layout: layoutRead)
        } catch {
            launchFailure(errorText(error))
        }
        start?.open(panes, say: { warnings.append($0) }, tell: launchFailure)
        warnings += own
        defer { for warning in warnings { active.showError(warning) } }
        reloadPanelPreferences()
        if layout.position_defined != 0, let window = view.window, let primary = NSScreen.screens.first {
            // Upstream's rectangle has its origin at the top of the main
            // screen; AppKit's at its bottom.
            let height = primary.frame.height
            var rect = NSRect(
                x: CGFloat(layout.left), y: height - CGFloat(layout.bottom),
                width: CGFloat(layout.right - layout.left), height: CGFloat(layout.bottom - layout.top))
            // A size the window cannot take is its smallest.
            rect.size.width = max(rect.width, window.minSize.width)
            rect.size.height = max(rect.height, window.minSize.height)
            let screen = NSScreen.screens.first { $0.visibleFrame.intersects(rect) } ?? NSScreen.main
            if let visible = screen?.visibleFrame {
                rect.size.width = min(rect.width, visible.width)
                rect.size.height = min(rect.height, visible.height)
                rect.origin.x = max(visible.minX, min(rect.minX, visible.maxX - rect.width))
                rect.origin.y = max(visible.minY, min(rect.minY, visible.maxY - rect.height))
                window.setFrame(rect, display: true)
                // As upstream's SW_SHOWMAXIMIZED: the frame is the window's
                // normal one, then the window is zoomed; the divider is placed
                // at the zoomed width it was saved at.
                normalFrame = window.frame
                if layout.maximized != 0, !window.isZoomed { window.zoom(nil) }
            }
        }
        view.layoutSubtreeIfNeeded()
        let width = split.bounds.width - split.dividerThickness
        split.fraction =
            layout.panels_defined != 0 && width > 0 ? min(1, max(0, CGFloat(layout.splitter) / width)) : 0.5
        split.applyFraction()
        return start
    }
    /// What upstream's CApp::Save keeps when 7zpfm closes: the window and
    /// panes, each pane's folder (in an archive, the folder holding it) and
    /// list mode, and Folders History. As upstream's, what cannot be saved
    /// does not stop the window closing (zpf_settings_store_warning_text says
    /// so at startup).
    func saveSession() {
        // A column just resized or dragged is kept too.
        for pane in panes { pane.flushArrangement() }
        var layout = ZpfmLayout()
        layout.panels = twoPanels ? 2 : 1
        layout.current = Int64(activeIndex)
        layout.panels_defined = 1
        let width = max(0, split.bounds.width - split.dividerThickness)
        layout.splitter = Int64((split.fraction * width).rounded())
        if let window = view.window, let primary = NSScreen.screens.first {
            // A zoomed window saves its normal frame and that it is zoomed, as
            // upstream saves rcNormalPosition and IsZoomed (FM.cpp).
            let zoomed = window.isZoomed
            let frame = zoomed ? normalFrame ?? window.frame : window.frame, height = primary.frame.height
            layout.maximized = zoomed ? 1 : 0
            layout.position_defined = 1
            layout.left = Int64(frame.minX.rounded())
            layout.top = Int64((height - frame.maxY).rounded())
            layout.right = Int64(frame.maxX.rounded())
            layout.bottom = Int64((height - frame.minY).rounded())
        }
        _ = zpfm_layout_save(&layout)
        // The writes at close are silent, as the layout's: a path that cannot
        // be read (out of memory) keeps the one saved before.
        for (index, pane) in panes.enumerated() {
            guard let path = try? pane.restorePath(), !path.isEmpty else { continue }
            _ = engineResult([path]) { zpf_panel_path_save(zpfm_settings_set, Int64(index), $0[0]) }
        }
        var modes = panes.map { Int64($0.listMode.rawValue) }
        _ = modes.withUnsafeMutableBufferPointer { zpf_list_modes_save(zpfm_settings_set, $0.baseAddress) }
        var flat = panes.map { ZpfFlatView(disk: 0, archive: $0.flatSettings.archive ? 1 : 0) }
        _ = flat.withUnsafeMutableBufferPointer { zpf_flat_view_save(zpfm_settings_set, $0.baseAddress) }
        try? panes.first?.engine.saveHistory()
    }
}
