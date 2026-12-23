import AppKit
import CZpfm
import Zpfm

/// Upstream's four list modes, then Tree view, 7zpfm's own (zpfm_tree.h):
/// Details' table with the folder listed as a tree.
enum NativeListMode: Int, Codable, CaseIterable {
    case large, small, list, details, tree
    /// Details and Tree view: the table, its columns and header.
    var table: Bool { self == .details || self == .tree }
    /// The mode's command: upstream's symbol, Tree view 7zpfm's own.
    var symbol: String {
        switch self {
        case .large: "IDM_VIEW_LARGE_ICONS"
        case .small: "IDM_VIEW_SMALL_ICONS"
        case .list: "IDM_VIEW_LIST"
        case .details: "IDM_VIEW_DETAILS"
        case .tree: "ZPF_VIEW_TREE"
        }
    }
}

@MainActor final class PaneIconItem: NSCollectionViewItem {
    override func loadView() {
        view = NSView()
        let label = NSTextField(labelWithString: "")
        let image = NSImageView()
        view.addSubview(label)
        view.addSubview(image)
        textField = label
        imageView = image
        label.lineBreakMode = .byTruncatingTail
        label.baseWritingDirection = .leftToRight
        view.wantsLayer = true
    }
    func configure(_ row: PaneRow, pane: PaneController, large: Bool, size: NSSize) {
        _ = view
        textField?.stringValue = row.label
        textField?.toolTip = row.label
        imageView?.image = pane.iconRequest(for: row).image
        view.frame.size = size
        if large {
            imageView?.frame = NSRect(x: (size.width - 32) / 2, y: size.height - 38, width: 32, height: 32)
            textField?.frame = NSRect(x: 3, y: 2, width: size.width - 6, height: size.height - 42)
            textField?.alignment = .center
            textField?.maximumNumberOfLines = 2
        } else {
            let rtl = view.userInterfaceLayoutDirection == .rightToLeft
            imageView?.frame = NSRect(
                x: rtl ? size.width - 19 : 3, y: (size.height - 16) / 2, width: 16, height: 16)
            textField?.frame = NSRect(x: rtl ? 3 : 23, y: 2, width: size.width - 26, height: size.height - 4)
            textField?.alignment = rtl ? .right : .left
            textField?.maximumNumberOfLines = 1
        }
        view.setAccessibilityLabel(row.label)
        marked = pane.markedItems.contains(row.id)
        deleted = row.deleted
        // The focused row's: ".." is id -1, as no item is.
        decorate(focused: pane.focusedRow >= 0 && (pane.item(at: pane.focusedRow)?.id ?? -1) == row.id)
    }
    override var isSelected: Bool { didSet { decorate(focused: focused) } }
    private var focused = false
    var marked = false
    var deleted = false
    func decorate(focused: Bool) {
        self.focused = focused
        // Upstream's colours (OnCustomDraw), as the Details rows show them.
        view.layer?.backgroundColor =
            (isSelected ? NSColor.selectedContentBackgroundColor : marked ? PaneRowView.tint : .clear).cgColor
        textField?.textColor =
            isSelected
            ? .alternateSelectedControlTextColor
            : deleted ? NSColor(red: 1, green: 0, blue: 0, alpha: 1) : marked ? .black : .labelColor
        view.layer?.borderColor = NSColor.keyboardFocusIndicatorColor.cgColor
        view.layer?.borderWidth = focused ? 1 : 0
    }
}

/// The selection band, upstream's list view marquee (zpf_display_band): a
/// drag that starts off an item (blank space; with Full row select off a cell
/// outside Name) selects the rows it covers, Command toggling them against the
/// selection it began with and Shift adding them; none in alternative
/// selection mode. The list scrolls past its edges.
@MainActor final class PaneBand {
    private let overlay = NSView()
    private var origin = NSPoint.zero
    private var modifiers: Int64 = 0
    private var armed = false
    private var active = false
    init() {
        overlay.wantsLayer = true
        overlay.layer?.borderWidth = 1
        overlay.layer?.borderColor = NSColor.selectedContentBackgroundColor.cgColor
        overlay.layer?.backgroundColor =
            NSColor.selectedContentBackgroundColor.withAlphaComponent(0.15).cgColor
    }
    /// After a press off an item (its own press already applied).
    func arm(_ pane: PaneController, at point: NSPoint, _ flags: NSEvent.ModifierFlags) {
        guard !pane.table.alternativeSelection, pane.displayCount > 0 else { return }
        armed = true
        active = false
        origin = point
        modifiers =
            (flags.contains(.shift) ? ZPF_KEY_SHIFT : 0)
            | (flags.contains(.command) || flags.contains(.control) ? ZPF_KEY_CTRL : 0)
    }
    /// A drag, the band's when it armed: the rows the rectangle covers.
    func drag(_ event: NSEvent, in view: NSView, _ pane: PaneController, rows: (NSRect) -> [Int64]) -> Bool {
        guard armed, let folder = pane.folder else { return false }
        let point = view.convert(event.locationInWindow, from: nil)
        if !active {
            guard abs(point.x - origin.x) + abs(point.y - origin.y) >= 4 else { return true }
            do { try folder.displayBand(ZPF_BAND_BEGIN, [], modifiers) } catch {
                armed = false
                pane.showError(L("Cannot select: %1", errorText(error)))
                return true
            }
            active = true
            view.addSubview(overlay)
        }
        view.autoscroll(with: event)
        let rect = NSRect(
            x: min(origin.x, point.x), y: min(origin.y, point.y), width: abs(point.x - origin.x),
            height: abs(point.y - origin.y))
        overlay.frame = rect
        do {
            // A band one point wide still touches the rows it crosses.
            try folder.displayBand(ZPF_BAND_MOVE, rows(rect.insetBy(dx: -1, dy: -1)), modifiers)
            try pane.syncSelection()
        } catch let error as EngineError where error.code == ZPFM_ERR_INVALID_ARG {
            // The folder was listed again (Auto Refresh): the band ends there.
            _ = end(pane)
        } catch { pane.showError(L("Cannot select: %1", errorText(error))) }
        return true
    }
    /// The button released: true when it ended a band (or its press).
    func end(_ pane: PaneController?) -> Bool {
        defer { armed = false }
        guard armed else { return false }
        if active {
            active = false
            overlay.removeFromSuperview()
            try? pane?.folder?.displayBand(ZPF_BAND_END, [], 0)
        }
        return true
    }
}

/// Geometry and events only. Item IDs and all selection state remain core-owned.
@MainActor
private final class PaneIconDelegate: NSObject, NSCollectionViewDataSource, NSCollectionViewDelegate {
    weak var owner: PaneIconView?
    func collectionView(_ collectionView: NSCollectionView, numberOfItemsInSection section: Int) -> Int {
        owner?.pane?.displayCount ?? 0
    }
    func collectionView(_ collectionView: NSCollectionView, itemForRepresentedObjectAt indexPath: IndexPath)
        -> NSCollectionViewItem
    {
        owner!.collectionView(collectionView, itemForRepresentedObjectAt: indexPath)
    }
    func collectionView(_ collectionView: NSCollectionView, didSelectItemsAt indexPaths: Set<IndexPath>) {
        owner?.projectAccessibilitySelection()
    }
    func collectionView(_ collectionView: NSCollectionView, didDeselectItemsAt indexPaths: Set<IndexPath>) {
        owner?.projectAccessibilitySelection()
    }
}

/// Rows of icons from the leading edge: the flow layout centres a lone column,
/// and one wider than the view.
@MainActor final class PaneIconLayout: NSCollectionViewFlowLayout {
    private func leading(_ attributes: NSCollectionViewLayoutAttributes) -> NSCollectionViewLayoutAttributes {
        guard scrollDirection == .vertical, let view = collectionView,
            itemSize.width * 2 > view.bounds.width,
            let moved = attributes.copy() as? NSCollectionViewLayoutAttributes
        else { return attributes }
        moved.frame.origin.x =
            view.userInterfaceLayoutDirection == .rightToLeft ? view.bounds.width - itemSize.width : 0
        return moved
    }
    override func layoutAttributesForElements(in rect: NSRect) -> [NSCollectionViewLayoutAttributes] {
        super.layoutAttributesForElements(in: rect).map(leading)
    }
    override func layoutAttributesForItem(at indexPath: IndexPath) -> NSCollectionViewLayoutAttributes? {
        super.layoutAttributesForItem(at: indexPath).map(leading)
    }
}

@MainActor final class PaneIconView: NSCollectionView {
    private let adapter = PaneIconDelegate()
    weak var pane: PaneController?
    let flowLayout = PaneIconLayout()
    private var projecting = false
    private var revealAfterLayout = false
    private var revealing = false
    override func setFrameSize(_ newSize: NSSize) {
        let crossChanged =
            pane?.listMode == .list ? newSize.height != frame.height : newSize.width != frame.width
        super.setFrameSize(newSize)
        if crossChanged {
            revealAfterLayout = true
            needsLayout = true
        }
    }
    override func layout() {
        super.layout()
        if revealAfterLayout {
            revealAfterLayout = false
            projecting = true
            reloadData()
            projecting = false
            sync()
            if let pane, pane.focusedRow >= 0 { reveal(pane.focusedRow) }
        }
    }
    /// The list's selection on hover (PaneController.hoverRow).
    lazy var hover = HoverSelect(
        self, row: { [unowned self] in pane?.hovers == true ? indexPathForItem(at: $0)?.item ?? -1 : -1 },
        select: { [unowned self] in pane?.hoverRow($0, $1) })
    private var dragArmed = false
    private let band = PaneBand()
    private var deferredClick: Int?
    /// The deferred click may edit the name (PaneController.nameClicked).
    private var nameClick = false
    private var pressed: IndexPath?
    private var pressPoint = NSPoint.zero
    override var acceptsFirstResponder: Bool { true }
    override init(frame: NSRect) {
        super.init(frame: frame)
        collectionViewLayout = flowLayout
        adapter.owner = self
        dataSource = adapter
        delegate = adapter
        isSelectable = true
        allowsMultipleSelection = true
        backgroundColors = [.controlBackgroundColor]
        register(PaneIconItem.self, forItemWithIdentifier: .init("file"))
        flowLayout.minimumLineSpacing = 0
        flowLayout.minimumInteritemSpacing = 0
        setAccessibilityLabel(L("Files"))
    }
    required init?(coder: NSCoder) { fatalError("Use init(frame:)") }
    func refresh() {
        guard let pane else { return }
        // The icons reflow: a pending press names an icon by its place.
        pressed = nil
        deferredClick = nil
        let large = pane.listMode == .large
        let font = NSFont.systemFont(ofSize: NSFont.systemFontSize)
        let width = pane.rows.reduce(CGFloat(128)) {
            max($0, ($1.label as NSString).size(withAttributes: [.font: font]).width + 30)
        }
        flowLayout.itemSize = large ? NSSize(width: 100, height: 84) : NSSize(width: width, height: 24)
        flowLayout.scrollDirection = pane.listMode == .list ? .horizontal : .vertical
        projecting = true
        reloadData()
        projecting = false
        sync()
    }
    func sync() {
        guard let pane else { return }
        projecting = true
        selectionIndexPaths = Set(pane.table.selectedRowIndexes.map { IndexPath(item: $0, section: 0) })
        projecting = false
        for item in visibleItems() {
            guard let item = item as? PaneIconItem, let index = indexPath(for: item)?.item else { continue }
            item.marked = pane.item(at: index).map { pane.markedItems.contains($0.id) } ?? false
            item.decorate(focused: index == pane.focusedRow)
        }
    }
    var stride: Int {
        let visible = enclosingScrollView?.contentSize ?? bounds.size
        return max(
            1,
            Int(
                pane?.listMode == .list
                    ? visible.height / flowLayout.itemSize.height : visible.width / flowLayout.itemSize.width)
        )
    }
    var page: Int {
        let visible = enclosingScrollView?.contentSize ?? bounds.size
        return stride
            * max(
                1,
                Int(
                    pane?.listMode == .list
                        ? visible.width / flowLayout.itemSize.width
                        : visible.height / flowLayout.itemSize.height))
    }
    func reveal(_ index: Int) {
        guard !revealing, let pane, (0..<pane.displayCount).contains(index) else { return }
        revealing = true
        defer { revealing = false }
        // The flow layout can rewrap after a scroller consumes viewport width.
        // Publish its final content extent before asking NSClipView to scroll;
        // otherwise AppKit clamps to the previous (shorter) document height.
        if let scroll = enclosingScrollView {
            for _ in 0..<2 {
                let viewport = scroll.contentSize
                flowLayout.invalidateLayout()
                flowLayout.prepare()
                let content = flowLayout.collectionViewContentSize
                frame.size =
                    pane.listMode == .list
                    ? NSSize(width: max(viewport.width, content.width), height: viewport.height)
                    : NSSize(width: viewport.width, height: max(viewport.height, content.height))
                scroll.layoutSubtreeIfNeeded()
            }
        }
        layoutSubtreeIfNeeded()
        guard let scroll = enclosingScrollView,
            let rect = flowLayout.layoutAttributesForItem(at: IndexPath(item: index, section: 0))?.frame
        else { return }
        let clip = scroll.contentView
        var origin = clip.bounds.origin
        if pane.listMode == .list {
            if rect.minX < origin.x {
                origin.x = rect.minX
            } else if rect.maxX > origin.x + clip.bounds.width {
                origin.x = rect.maxX - clip.bounds.width
            }
        } else {
            if rect.minY < origin.y {
                origin.y = rect.minY
            } else if rect.maxY > origin.y + clip.bounds.height {
                origin.y = rect.maxY - clip.bounds.height
            }
        }
        clip.scroll(to: origin)
        scroll.reflectScrolledClipView(clip)
    }
    func collectionView(_ collectionView: NSCollectionView, numberOfItemsInSection section: Int) -> Int {
        pane?.displayCount ?? 0
    }
    func collectionView(_ collectionView: NSCollectionView, itemForRepresentedObjectAt indexPath: IndexPath)
        -> NSCollectionViewItem
    {
        let item = makeItem(withIdentifier: .init("file"), for: indexPath) as! PaneIconItem
        if let pane, let row = pane.displayed(indexPath.item) {
            item.configure(row, pane: pane, large: pane.listMode == .large, size: flowLayout.itemSize)
        }
        return item
    }
    func collectionView(_ collectionView: NSCollectionView, didSelectItemsAt indexPaths: Set<IndexPath>) {
        projectAccessibilitySelection()
    }
    func collectionView(_ collectionView: NSCollectionView, didDeselectItemsAt indexPaths: Set<IndexPath>) {
        projectAccessibilitySelection()
    }
    fileprivate func projectAccessibilitySelection() {
        guard !projecting, let pane else { return }
        pane.table.selectRowIndexes(IndexSet(selectionIndexPaths.map(\.item)), byExtendingSelection: false)
        sync()
    }
    override func menu(for event: NSEvent) -> NSMenu? {
        pane?.nameEdit?.end(true)
        pane?.dropNameClick()
        pressed = nil
        deferredClick = nil
        dragArmed = false
        window?.makeFirstResponder(self)
        return pane?.contextMenu(
            row: indexPathForItem(at: convert(event.locationInWindow, from: nil))?.item ?? -1)
    }
    /// The right button as the list's (PaneTable): the menu on release, a
    /// right drag from a folder on disk.
    private var rightPress: NSEvent?
    override func rightMouseDown(with event: NSEvent) {
        hover.pressed(event)
        pane?.nameEdit?.end(true)
        pane?.dropNameClick()
        pressed = nil
        deferredClick = nil
        dragArmed = false
        rightPress = event
    }
    override func rightMouseDragged(with event: NSEvent) {
        guard let press = rightPress,
            abs(event.locationInWindow.x - press.locationInWindow.x)
                + abs(event.locationInWindow.y - press.locationInWindow.y) >= 4
        else { return }
        // Where no drag starts, the release still shows the menu. A provider
        // that cannot be read starts the drag, which says why.
        guard let pane, pane.offers({ try pane.filesystemDirectory }),
            let index = indexPathForItem(at: convert(press.locationInWindow, from: nil))
        else { return }
        rightPress = nil
        window?.makeFirstResponder(self)
        _ = pane.contextMenu(row: index.item)
        NativeFileClipboard.shared.beginDrag(pane, view: self, event: event, right: true)
    }
    override func rightMouseUp(with event: NSEvent) {
        guard let press = rightPress else { return }
        rightPress = nil
        if let menu = menu(for: press) { NSMenu.popUpContextMenu(menu, with: event, for: self) }
    }
    override func mouseDown(with event: NSEvent) {
        hover.pressed(event)
        if event.modifierFlags.contains(.control) {
            if let menu = menu(for: event) { NSMenu.popUpContextMenu(menu, with: event, for: self) }
            return
        }
        pressed = nil
        dragArmed = false
        deferredClick = nil
        nameClick = false
        guard let pane else { return }
        pane.dropNameClick()
        if pane.table.singleClick && event.clickCount > 1 { return }
        let focused = window?.firstResponder === self
        window?.makeFirstResponder(self)
        pane.activate?()
        guard let index = indexPathForItem(at: convert(event.locationInWindow, from: nil)) else {
            pane.pressRow(-1, event.modifierFlags)
            band.arm(pane, at: convert(event.locationInWindow, from: nil), event.modifierFlags)
            return
        }
        // ".." is not dragged.
        dragArmed = !pane.isParent(index.item)
        pressPoint = event.locationInWindow
        let modifiers = event.modifierFlags.intersection([.shift, .command, .control, .option])
        if pane.table.singleClick && modifiers.isEmpty {
            pressed = index
            pressPoint = event.locationInWindow
        }
        if modifiers.isEmpty && selectionIndexPaths.contains(index) && event.clickCount == 1 {
            deferredClick = index.item
            nameClick = focused && !pane.table.singleClick && index.item == pane.focusedRow
        } else {
            pane.pressRow(index.item, event.modifierFlags)
        }
        if !pane.table.singleClick && event.clickCount == 2 { pane.openRow(index.item) }
    }
    override func mouseDragged(with event: NSEvent) {
        pressed = nil
        if let pane,
            band.drag(
                event, in: self, pane,
                rows: {
                    (self.collectionViewLayout?.layoutAttributesForElements(in: $0) ?? []).compactMap {
                        $0.indexPath.map { Int64($0.item) }
                    }
                })
        {
            return
        }
        guard dragArmed,
            abs(event.locationInWindow.x - pressPoint.x) + abs(event.locationInWindow.y - pressPoint.y) >= 4
        else { return }
        dragArmed = false
        deferredClick = nil
        if let pane { NativeFileClipboard.shared.beginDrag(pane, view: self, event: event) }
    }
    private func dropRow(_ sender: NSDraggingInfo) -> Int {
        indexPathForItem(at: convert(sender.draggingLocation, from: nil))?.item ?? -1
    }
    override func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation { draggingUpdated(sender) }
    override func draggingUpdated(_ sender: NSDraggingInfo) -> NSDragOperation {
        guard let pane else { return [] }
        return NativeFileClipboard.shared.dragOperation(sender, pane: pane, row: dropRow(sender))
    }
    override func prepareForDragOperation(_ sender: NSDraggingInfo) -> Bool {
        !draggingUpdated(sender).isEmpty
    }
    override func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
        guard let pane else { return false }
        return NativeFileClipboard.shared.drop(sender, pane: pane, row: dropRow(sender))
    }
    override func mouseUp(with event: NSEvent) {
        if band.end(pane) { return }
        dragArmed = false
        if let deferredClick {
            pane?.pressRow(deferredClick, [])
            if nameClick { pane?.nameClicked(deferredClick, at: pressPoint) }
        }
        deferredClick = nil
        let previous = pressed
        pressed = nil
        guard let pane, pane.table.singleClick, let previous, event.clickCount == 1,
            event.modifierFlags.intersection([.shift, .command, .control, .option]).isEmpty,
            previous == indexPathForItem(at: convert(event.locationInWindow, from: nil)),
            abs(event.locationInWindow.x - pressPoint.x) + abs(event.locationInWindow.y - pressPoint.y) < 4
        else { return }
        pane.openRow(previous.item)
    }
    override func keyDown(with event: NSEvent) {
        pane?.dropNameClick()
        if pane?.handleKey(event) != true { super.keyDown(with: event) }
    }
    override func flagsChanged(with event: NSEvent) {
        pane?.shiftChanged(event)
        super.flagsChanged(with: event)
    }
    override func scrollWheel(with event: NSEvent) {
        guard pane?.listMode == .list, let clip = enclosingScrollView?.contentView else {
            super.scrollWheel(with: event)
            return
        }
        let delta = event.scrollingDeltaX == 0 ? event.scrollingDeltaY : event.scrollingDeltaX
        clip.scroll(
            to: NSPoint(x: max(0, min(frame.width - clip.bounds.width, clip.bounds.minX - delta)), y: 0))
        enclosingScrollView?.reflectScrolledClipView(clip)
    }
}

/// The status bar's free-space line, a 7zpfm addition (DIVERGENCES.md), in
/// 7-Zip's own units (zpf_display_space_text). The space is read off the main
/// thread: statfs on a hung network mount blocks, and must not block the
/// window (as Qt's ZpfSpaceReader). One read per path runs at a time, and at
/// most four that started in the last 5 seconds; a read older than that is
/// taken as hung and holds no place. Only the latest request waits.
enum NativeCapacity {
    /// The space of the filesystem the core reads for path (zpf_space_path's;
    /// spaceExisting); nil when unknown.
    nonisolated static func read(_ path: String) -> (available: Int64, total: Int64)? {
        let at = spaceExisting(path)
        guard !at.isEmpty,
            let values = try? fileURL(at).resourceValues(forKeys: [
                .volumeAvailableCapacityKey, .volumeTotalCapacityKey
            ]),
            let available = values.volumeAvailableCapacity, let total = values.volumeTotalCapacity,
            available >= 0, total >= 0
        else { return nil }
        return (Int64(available), Int64(total))
    }
    @MainActor static func text(_ space: (available: Int64, total: Int64)?) -> String {
        guard let space else { return L("Space unavailable") }
        return coreText {
            zpf_display_space_text(UInt64(space.available), UInt64(space.total), $0, $1, $2, $3)
        }
    }
}

@MainActor final class NativeCapacityReader {
    /// The line for a path, once its read has returned.
    var done: ((String, String) -> Void)?
    private var running: [String: Date] = [:]
    private var waiting: String?
    private var retry = false
    func request(_ path: String) {
        guard !path.isEmpty else {
            done?(path, NativeCapacity.text(nil))
            return
        }
        guard running[path] == nil else { return }
        let now = Date()
        guard running.values.filter({ now.timeIntervalSince($0) < 5 }).count < 4 else {
            // Tried again once a read can be taken as hung, as Qt's reader.
            waiting = path
            if !retry {
                retry = true
                DispatchQueue.main.asyncAfter(deadline: .now() + 5) {
                    MainActor.assumeIsolated {
                        self.retry = false
                        if let next = self.waiting {
                            self.waiting = nil
                            self.request(next)
                        }
                    }
                }
            }
            return
        }
        running[path] = now
        let started = startWorkerThread {
            let space = NativeCapacity.read(path)
            DispatchQueue.main.async {
                MainActor.assumeIsolated { self.finished(path, NativeCapacity.text(space)) }
            }
        }
        if started != ZPFM_OK {
            running[path] = nil
            done?(path, resultText(started))
        }
    }
    private func finished(_ path: String, _ text: String) {
        running[path] = nil
        done?(path, text)
        if let next = waiting {
            waiting = nil
            request(next)
        }
    }
}

@MainActor final class NativeTotalsScan: NSObject {
    var canceled = false
    /// Made as it first shows: a change that ends sooner makes no window.
    lazy var panel = NSPanel(
        contentRect: NSRect(x: 0, y: 0, width: 340, height: 100), styleMask: [.titled], backing: .buffered,
        defer: false)
    private var made = false
    var session: NSApplication.ModalSession?
    var started = Date()
    /// When its events last ran: at most every 50 ms, the work asking far more often.
    private var ran = Date.distantPast
    /// The panel shows once the count has run this long (seconds): a short
    /// count shows nothing, as upstream's.
    var delay: TimeInterval = 0
    /// Its title, and a line below it (Tree view names the folder).
    var title = frontendText(ZPF_FRONTEND_TEXT_TOTALS)
    var detail = ""
    /// How long a Tree view change or a Flat View listing on disk runs before
    /// its panel shows (ZPF_WAIT_WINDOW_MS); tests show it at once, and are
    /// told when it shows (its Cancel).
    static var listingDelay = TimeInterval(ZPF_WAIT_WINDOW_MS) / 1000
    static var shown: ((NativeTotalsScan) -> Void)?
    let cancelButton = NSButton()
    @objc func cancel() { canceled = true }
    func show() {
        made = true
        nativeSetWindowTitle(panel, title)
        cancelButton.title = L("Cancel")
        cancelButton.bezelStyle = .rounded
        cancelButton.target = self
        cancelButton.action = #selector(cancel)
        cancelButton.frame = NSRect(x: 120, y: 30, width: 100, height: 32)
        cancelButton.keyEquivalent = "\u{1b}"
        // The panel as wide as its Cancel needs, centred, never narrower
        // than upstream's.
        cancelButton.sizeToFit()
        let button = max(100, cancelButton.frame.width), width = max(340, button + 40)
        panel.setContentSize(NSSize(width: width, height: 100))
        cancelButton.frame = NSRect(x: (width - button) / 2, y: 30, width: button, height: 32)
        panel.contentView?.addSubview(cancelButton)
        if !detail.isEmpty {
            let line = NSTextField(labelWithString: detail)
            line.lineBreakMode = .byTruncatingMiddle
            line.frame = NSRect(x: 20, y: 68, width: width - 40, height: 18)
            panel.contentView?.addSubview(line)
        }
        panel.center()
        panel.makeKeyAndOrderFront(nil)
        session = NSApp.beginModalSession(for: panel)
        Self.shown?(self)
    }
    /// Asked as the work goes on: the panel shows once the delay has passed,
    /// its events run, and 1 once Cancel was pressed.
    func step() -> Int64 {
        if session == nil, Date().timeIntervalSince(started) >= delay { show() }
        if let session, Date().timeIntervalSince(ran) >= 0.05 {
            _ = NSApp.runModalSession(session)
            ran = Date()
        }
        return canceled ? 1 : 0
    }
    private func finish() {
        if let session { NSApp.endModalSession(session) }
        if made { panel.orderOut(nil) }
        session = nil
    }
    func run<Result>(_ body: (UnsafePointer<ZpfmReadCallbacks>) throws -> Result) throws -> Result {
        started = Date()
        if delay <= 0 { show() }
        defer { finish() }
        var callbacks = ZpfmReadCallbacks()
        callbacks.struct_size = Int64(MemoryLayout<ZpfmReadCallbacks>.size)
        callbacks.user = Unmanaged.passUnretained(self).toOpaque()
        callbacks.progress = { opaque, _, _, _, _ in
            MainActor.assumeIsolated {
                guard let opaque else { return 1 }
                return Unmanaged<NativeTotalsScan>.fromOpaque(opaque).takeUnretainedValue().step()
            }
        }
        return try body(&callbacks)
    }
    /// The same for a call that takes a cancel callback (zpfm_tree.h).
    func cancelling<Result>(_ body: (Tree.Cancel, UnsafeMutableRawPointer?) throws -> Result) throws -> Result
    {
        started = Date()
        if delay <= 0 { show() }
        defer { finish() }
        let cancel: Tree.Cancel = { opaque in
            MainActor.assumeIsolated {
                guard let opaque else { return 1 }
                return Unmanaged<NativeTotalsScan>.fromOpaque(opaque).takeUnretainedValue().step()
            }
        }
        return try body(cancel, Unmanaged.passUnretained(self).toOpaque())
    }
}

/// Tree view's changes (zpfm_tree.h): the indicator, Expand All and
/// Collapse All, Right and Left.
@MainActor extension PaneController {
    /// The focused item's path below the pane's folder, as it is shown;
    /// empty for none. A focus read that fails throws, never "none"; out of
    /// memory there, small, ends 7zpfm at the fatal exit (outOfMemoryExit).
    var focusedName: String {
        get throws {
            guard let folder else { return "" }
            let focus = try exitingOnOutOfMemory { try folder.focus() }
            guard focus >= 0 else { return "" }
            return rows.first(where: { $0.id == focus })?.shown ?? ""
        }
    }
    /// A change that may list folders, with a progress panel after half a
    /// second whose Cancel stops it, as View's folder totals; then the rows
    /// are read again and the expanded folders watched (an expansion's
    /// coverage armed before it lists, armExpansion). nil when it was
    /// cancelled or failed: a failure is said, with the folder's name, once
    /// the rows and the status line are shown again. lists: the change may
    /// list a folder (an expansion), which lists an expanded one again into
    /// items indexed afresh: its rows are read again even in the same order.
    func changeTree<Result>(
        _ name: String, lists: Bool, _ body: (Tree.Cancel, UnsafeMutableRawPointer?) throws -> Result
    ) -> Result? {
        let scan = NativeTotalsScan()
        scan.title = L("Tree View")
        scan.detail = name
        scan.delay = NativeTotalsScan.listingDelay
        var result: Result?
        var said: [String] = []
        if lists { armExpansion() }
        do {
            result = try scan.cancelling(body)
        } catch let error as EngineError
            where error.code == ZPFM_ERR_ABORTED || error.code == ZPFM_ERR_NOT_SUPPORTED
        {
            // Cancelled, or nothing there to change: nothing to say.
            result = nil
        } catch {
            said.append(frontendText(ZPF_FRONTEND_TEXT_OPEN, name, errorText(error)))
        }
        do {
            // A collapse, a move, or a change that failed (the folder as it
            // was) and keeps the order: the same rows, only their indicators
            // read again.
            if !(lists && result != nil), let folder, try folder.order() == rows.map(\.id) {
                for index in rows.indices {
                    guard let place = folder.treeItem(rows[index].id) else { continue }
                    rows[index].depth = Int(place.depth)
                    rows[index].treeFlags = place.flags
                }
                table.reloadData()
                try syncSelection()
            } else {
                try reloadDisplay()
            }
        } catch {
            // Rows that cannot be read again are not shown as they were: an
            // item's index moves when a folder above it expands.
            rows = []
            table.cancelPendingOpen()
            table.reloadData()
            said.append(frontendText(ZPF_FRONTEND_TEXT_UPDATE_DISPLAY, errorText(error)))
        }
        rebuildWatches()
        // After the projection and the watches, which say the status line
        // again: the failure kept with the refresh's warnings.
        if !said.isEmpty {
            showError(([refreshWarning] + said).filter { !$0.isEmpty }.joined(separator: " "))
        }
        return result
    }
    /// Expands or collapses a row's folder, with all everything below it
    /// (Expand All, Collapse All, Option with a press on the indicator).
    func changeTree(row: Int, expand: Bool, all: Bool) {
        guard let folder, let tree, let item = item(at: row) else { return }
        _ = changeTree(item.shown, lists: expand) { cancel, data in
            try tree.change(folder, item.id, expand: expand, all: all, cancel: cancel, data: data)
        }
        if focusedRow >= 0 { table.scrollRowToVisible(focusedRow) }
    }
    /// What a command that removes the items it acts on takes after Tree
    /// view's question: every operated item, or the rows shown (No).
    enum HiddenItems { case all, shown }
    /// Tree view: before such a command (symbol, as zpf_tree_question takes
    /// it), the question about selected items hidden in collapsed folders, in
    /// the core's words: Yes acts on all, No on the rows shown, Cancel on
    /// none (nil; No with none shown too). hidden: their count, or nil to ask
    /// the folder. .all with no question. A count or words that cannot be
    /// read are said, as Cancel: never "none hidden".
    func askHiddenItems(_ symbol: String, hidden given: Int64? = nil) -> HiddenItems? {
        let text: String
        do {
            let hidden = try given ?? folder?.treeQuestion(symbol) ?? 0
            guard hidden > 0 else { return .all }
            text = try Folder.treeQuestionText(hidden)
        } catch {
            showError(errorText(error))
            return nil
        }
        let lines = text.components(separatedBy: "\n")
        let alert = NSAlert()
        alert.window.identifier = NSUserInterfaceItemIdentifier("ZpfHiddenItemsQuestion")
        alert.messageText = lines[0]
        alert.informativeText = lines.dropFirst().joined(separator: "\n")
        // Nothing is removed on Return alone.
        for title in [L("Cancel"), L("No"), L("Yes")] { alert.addButton(withTitle: title) }
        alert.buttons[0].keyEquivalent = "\u{1b}"
        switch alert.runModal() {
        case .alertThirdButtonReturn:
            return .all
        case .alertSecondButtonReturn:
            // No with every operated item hidden acts on none: as Cancel. Shown
            // items that cannot be read are said, and act on none.
            guard given == nil else { return .shown }
            do {
                if try folder?.selection(ZPF_SEL_OPERATED_SHOWN).isEmpty != false { return nil }
            } catch {
                showError(errorText(error))
                return nil
            }
            return .shown
        default:
            return nil
        }
    }
    /// The operated items, or with .shown those the rows show (Tree view).
    func operated(_ kind: Int64, _ which: HiddenItems) throws -> Set<Int64> {
        try folder?.selection(which == .shown ? ZPF_SEL_OPERATED_SHOWN : kind) ?? []
    }
    /// Expand All and Collapse All act on the focused folder, one that expands.
    var focusedTreeRow: Int? {
        guard treeShown, focusedRow >= 0, let item = item(at: focusedRow),
            item.treeFlags & ZPF_TREE_EXPANDABLE != 0
        else { return nil }
        return focusedRow
    }
}

@MainActor extension PaneController {
    /// View (F3) as upstream's EditItem: on disk, with folders among the
    /// operated items, their totals are counted into the list and nothing
    /// opens. False when there are none to count. A provider that cannot be
    /// read is said as View's failure, and nothing opens.
    func countOperatedFolders() -> Bool {
        guard allows("IDM_FILE_VIEW"), let folder else { return false }
        do {
            guard try filesystemDirectory != nil else { return false }
        } catch {
            showError(L("Cannot start viewer/editor: %1", errorText(error)))
            return true
        }
        let scan = NativeTotalsScan()
        scan.delay = TimeInterval(ZPF_WAIT_WINDOW_MS) / 1000
        do {
            let outcome = try scan.run { folder.calculateOperatedTotals(callbacks: $0) }
            guard outcome.counted > 0 || outcome.result != ZPFM_OK else { return false }
            try reloadDisplay()
            // The first folder that could not be counted, by name, with its reason.
            if outcome.result != ZPFM_OK && outcome.result != ZPFM_ERR_ABORTED {
                // A name that cannot be read leaves the reason said alone.
                let name = (try? operatedRows([outcome.failed]))?.first.map { $0.shown + ": " } ?? ""
                showError(frontendText(ZPF_FRONTEND_TEXT_TOTALS_FAILED, name + resultText(outcome.result)))
            }
        } catch { showError(frontendText(ZPF_FRONTEND_TEXT_TOTALS_FAILED, errorText(error))) }
        return true
    }
    /// Folders among the operated items on disk, which View counts. Items
    /// or a provider that cannot be read offer View, which counts them or
    /// says why.
    var operatedFoldersOnDisk: Bool {
        guard allows("IDM_FILE_VIEW"), let folder else { return false }
        do {
            guard try filesystemDirectory != nil else { return false }
            return try operatedRows(folder.selection(ZPFM_SEL_OPERATED)).contains(where: \.isFolder)
        } catch { return true }
    }
}

extension MetadataColumn {
    // Provider-defined property names are metadata, not application source keys.
    var caption: String { Self.caption(name: name, named: named) }
    static func caption(name: String, named: Bool) -> String { named ? name : L(name) }
}
