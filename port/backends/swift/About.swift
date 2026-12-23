import AppKit
import CZpfm
import Zpfm

@MainActor final class AboutWindow: NSWindow {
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

@MainActor final class AboutController: NSWindowController, NSWindowDelegate {
    let stack = NSStackView()
    let ok = NSButton(title: L("OK"), target: nil, action: nil)
    let licences = NSButton(title: NativeLocalisation.caption(L("&Licences…")), target: nil, action: nil)
    let homepage = NSButton(title: "www.7-zip.org", target: nil, action: nil)
    let github = NSButton(title: L("7zpfm Github"), target: nil, action: nil)
    var openURL: (URL) -> Bool = { NSWorkspace.shared.open($0) }
    private(set) var licenceController: LicenceController?
    static var architecture: String {
        #if arch(arm64)
            return "arm64"
        #elseif arch(x86_64)
            return "x86_64"
        #else
            return "native"
        #endif
    }
    init() {
        let window = AboutWindow(
            contentRect: NSRect(x: 0, y: 0, width: 480, height: 380),
            styleMask: [.titled, .closable], backing: .buffered, defer: false)
        super.init(window: window)
        window.onCancel = { [weak self] in self?.dismiss() }
        nativeSetWindowTitle(window, L(AboutResources.title))
        window.isReleasedWhenClosed = false
        window.delegate = self
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 12
        let logo = NSImageView()
        // As Qt's: a logo that cannot be read leaves the place empty.
        logo.image = AboutResources.data["7zipLogo.ico"].flatMap { NSImage(data: $0) }
        logo.imageScaling = .scaleProportionallyUpOrDown
        logo.setAccessibilityLabel(L("7-Zip logo"))
        logo.widthAnchor.constraint(equalToConstant: 110).isActive = true
        logo.heightAnchor.constraint(equalToConstant: 64).isActive = true
        stack.addArrangedSubview(logo)
        for (id, value) in [
            ("product", L(AboutResources.product)),
            ("productVersion", "7zpfm \(AboutResources.productVersion)"),
            ("version", "7-Zip \(AboutResources.version) (\(Self.architecture))"),
            ("date", AboutResources.date), ("copyright", AboutResources.copyright),
            ("info", L(AboutResources.info)), ("licenceInfo", L(AboutResources.licenceInfo))
        ] {
            let label = NSTextField(wrappingLabelWithString: value)
            label.identifier = NSUserInterfaceItemIdentifier(id)
            label.isSelectable = true
            stack.addArrangedSubview(label)
            label.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true
        }
        licences.target = self
        licences.action = #selector(showLicences)
        stack.addArrangedSubview(licences)
        homepage.target = self
        homepage.action = #selector(openHomepage)
        github.target = self
        github.action = #selector(openGithub)
        ok.target = self
        ok.action = #selector(dismiss)
        ok.keyEquivalent = "\r"
        let buttons = NSStackView(views: [github, homepage, ok])
        buttons.spacing = 12
        stack.addArrangedSubview(buttons)
        Self.install(stack, in: window)
        window.setContentSize(NSSize(width: 480, height: stack.fittingSize.height + 40))
    }
    required init?(coder: NSCoder) { fatalError("Use init()") }
    static func install(_ view: NSView, in window: NSWindow) {
        let content = window.contentView!
        view.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(view)
        NSLayoutConstraint.activate([
            view.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 20),
            view.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -20),
            view.topAnchor.constraint(equalTo: content.topAnchor, constant: 20),
            view.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -20)
        ])
    }
    func run() {
        guard let window else { return }
        window.center()
        window.makeKeyAndOrderFront(nil)
        NSApp.runModal(for: window)
        window.orderOut(nil)
    }
    @objc func dismiss() {
        NSApp.stopModal()
        window?.orderOut(nil)
    }
    override func cancelOperation(_ sender: Any?) { dismiss() }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        dismiss()
        return false
    }
    @objc func openHomepage() { openWebsite(AboutResources.homepage) }
    @objc func openGithub() { openWebsite(AboutResources.github) }
    /// A seam, nil until a test sets it: the result a refusal's words fail
    /// with before the core is asked.
    static var websiteFailure: Int64?
    /// Opens address; a refusal is said in the core's words
    /// (zpf_frontend_text), UI words outside any operation: out of memory
    /// ends 7zpfm at the fatal exit (outOfMemoryExit), so the alert never
    /// shows without them; any other failure is said in their place.
    private func openWebsite(_ address: String) {
        guard !openURL(URL(string: address)!) else { return }
        let failure =
            Self.websiteFailure.map { (text: "", result: $0) }
            ?? engineRead([address, ""]) { text in
                coreTextResult {
                    zpf_frontend_text(ZPF_FRONTEND_TEXT_BROWSER, text[0], text[1], $0, $1, $2, $3)
                }
            }
        if failure.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        let alert = NSAlert()
        alert.messageText = L("Website")
        alert.informativeText = failure.result == ZPFM_OK ? failure.text : resultText(failure.result)
        alert.addButton(withTitle: L("OK"))
        alert.runModalDeclining()
    }
    @objc func showLicences() {
        let controller = LicenceController()
        licenceController = controller
        controller.run()
        licenceController = nil
    }
    @objc static func showAbout(_ sender: Any?) { AboutController().run() }
    static func installMenu(in menu: NSMenu) {
        let item = NSMenuItem(
            title: L(AboutResources.title), action: #selector(showAbout(_:)), keyEquivalent: "")
        item.target = AboutController.self
        menu.insertItem(item, at: 0)
        menu.insertItem(.separator(), at: 1)
    }
}

@MainActor final class LicenceController: NSWindowController, NSWindowDelegate {
    let tabs = NSTabView()
    let closeButton = NSButton(title: L("Close"), target: nil, action: nil)
    private(set) var texts: [NSTextView] = []
    init() {
        let window = AboutWindow(
            contentRect: NSRect(x: 0, y: 0, width: 760, height: 560),
            styleMask: [.titled, .closable, .resizable], backing: .buffered, defer: false)
        super.init(window: window)
        window.onCancel = { [weak self] in self?.dismiss() }
        nativeSetWindowTitle(window, L("Licences — 7zpfm"))
        window.minSize = NSSize(width: 480, height: 300)
        window.isReleasedWhenClosed = false
        window.delegate = self
        for (index, file) in AboutResources.files.enumerated() {
            let text = NSTextView(frame: NSRect(x: 0, y: 0, width: 680, height: 420))
            text.isEditable = false
            text.isSelectable = true
            text.isRichText = false
            text.font = .monospacedSystemFont(ofSize: 12, weight: .regular)
            // As Qt's: a licence that cannot be read says so.
            text.string =
                AboutResources.data[file].flatMap { String(data: $0, encoding: .utf8) }
                ?? frontendText(ZPF_FRONTEND_TEXT_LICENCE)
            text.isHorizontallyResizable = true
            text.isVerticallyResizable = true
            text.maxSize = NSSize(
                width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
            text.textContainer?.widthTracksTextView = false
            text.textContainer?.containerSize = text.maxSize
            text.setAccessibilityLabel(L(AboutResources.tabs[index]))
            let scroll = NSScrollView()
            scroll.documentView = text
            scroll.hasVerticalScroller = true
            scroll.hasHorizontalScroller = true
            let item = NSTabViewItem(identifier: file)
            item.label = L(AboutResources.tabs[index])
            item.view = scroll
            tabs.addTabViewItem(item)
            texts.append(text)
        }
        closeButton.target = self
        closeButton.action = #selector(dismiss)
        closeButton.keyEquivalent = "\r"
        let stack = NSStackView(views: [tabs, closeButton])
        stack.orientation = .vertical
        stack.alignment = .trailing
        stack.spacing = 12
        tabs.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true
        AboutController.install(stack, in: window)
        // The tab view as wide as its titles need, as the Options window's
        // (OptionsController): AppKit cuts short titles that do not fit.
        window.contentView?.layoutSubtreeIfNeeded()
        if let titles = tabs.subviews.lazy.compactMap({ $0 as? NSSegmentedControl }).first {
            let lacking = titles.intrinsicContentSize.width - titles.bounds.width
            if lacking > 0 {
                tabs.widthAnchor.constraint(
                    greaterThanOrEqualToConstant: tabs.alignmentRect(forFrame: tabs.frame).width + lacking
                ).isActive = true
            }
        }
    }
    required init?(coder: NSCoder) { fatalError("Use init()") }
    func run() {
        guard let window else { return }
        window.center()
        window.makeKeyAndOrderFront(nil)
        NSApp.runModal(for: window)
        window.orderOut(nil)
    }
    @objc func dismiss() {
        NSApp.stopModal()
        window?.orderOut(nil)
    }
    override func cancelOperation(_ sender: Any?) { dismiss() }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        dismiss()
        return false
    }
}
