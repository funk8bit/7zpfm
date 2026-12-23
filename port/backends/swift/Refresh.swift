import AppKit
import CoreServices
import Darwin
import Zpfm
import CZpfm

// What a stream's callback reads: the canonical root it was started at. An
// event counts when it concerns the root itself or one of its own entries
// (in Flat View, anything below it; in Tree view, the entries of its expanded
// folders); when the root stands in for a location that has gone, only that
// entry.
private final class RefreshFilter {
    weak var watch: NativeRefreshWatch?
    let generation: Int
    let root: [UInt8]
    let entry: String?
    let subtree: Bool
    /// Tree view's expanded folders, by their paths below the root (nil:
    /// everything below counts). Set on the main queue, where the stream
    /// delivers.
    var folders: Set<String>?
    init(watch: NativeRefreshWatch, generation: Int, root: [UInt8], entry: String?, subtree: Bool) {
        self.watch = watch
        self.generation = generation
        self.root = root
        self.entry = entry
        self.subtree = subtree
    }
    func counts(_ path: UnsafePointer<CChar>, _ flags: FSEventStreamEventFlags) -> Bool {
        let dropped = kFSEventStreamEventFlagUserDropped | kFSEventStreamEventFlagKernelDropped
        if flags & FSEventStreamEventFlags(dropped) != 0 { return true }
        let bytes = UnsafeRawPointer(path).assumingMemoryBound(to: UInt8.self)
        let slash = UInt8(ascii: "/")
        var length = strlen(path)
        if length > 1 && bytes[length - 1] == slash { length -= 1 }
        // A subtree to scan again counts when it holds the root.
        let rescan = flags & FSEventStreamEventFlags(kFSEventStreamEventFlagMustScanSubDirs) != 0
        if rescan, length < root.count, memcmp(bytes, root, length) == 0,
            length == 1 || root[length] == slash
        {
            return true
        }
        guard length >= root.count, memcmp(bytes, root, root.count) == 0 else { return false }
        if length == root.count { return true }
        let start = root == [slash] ? 1 : root.count + 1
        guard length > start, bytes[start - 1] == slash else { return false }
        if subtree {
            guard let folders else { return true }
            // An entry of an expanded folder, or the folder itself (renamed
            // or removed); an entry of the root is one of its own.
            let below = String(
                decoding: UnsafeBufferPointer(start: bytes + start, count: length - start), as: UTF8.self)
            let parent = (below as NSString).deletingLastPathComponent
            return parent.isEmpty || folders.contains(parent) || folders.contains(below)
        }
        guard memchr(bytes + start, Int32(slash), length - start) == nil else { return false }
        guard let entry else { return true }
        // Compared as the file system compares names: case and composition
        // need not match the name the user gave.
        let name = String(
            decoding: UnsafeBufferPointer(start: bytes + start, count: length - start), as: UTF8.self)
        return name.compare(entry, options: .caseInsensitive) == .orderedSame
    }
}

private let refreshEvents: FSEventStreamCallback = { _, info, count, paths, flags, _ in
    guard let info else { return }
    let filter = Unmanaged<RefreshFilter>.fromOpaque(info).takeUnretainedValue()
    let list = paths.assumingMemoryBound(to: UnsafePointer<CChar>.self)
    guard (0..<count).contains(where: { filter.counts(list[$0], flags[$0]) }) else { return }
    // The stream delivers on the main queue.
    let watch = filter.watch, generation = filter.generation
    MainActor.assumeIsolated { watch?.arrived(generation) }
}

// Auto Refresh, as 7zFM watches the folder it shows (FSFolder.cpp,
// FindFirstChangeNotification): its entries being added, removed or renamed,
// or changing attributes, size or last-write time, and not the entries of its
// subfolders; in Flat View those too, which 7zFM does not do. One FSEvents
// stream per pane, rooted at the shown folder or at the archive file that
// holds the shown archive folder, so that the root's own removal, renaming or
// replacement is seen as well. A stream holds no descriptors, whatever the
// folder holds; one event-only descriptor on the folder above sees it
// renamed, removed or unmounted, and a check of its path each second a
// folder further up renamed or moved.
@MainActor final class NativeRefreshWatch {
    struct Failure {
        let path: String
        let reason: String
    }
    private struct Bound: Equatable {
        let path: String
        let entry: String?
        let subtree: Bool
        let canonical: String
    }
    nonisolated(unsafe) private var stream: FSEventStreamRef?
    nonisolated(unsafe) private var parent: DispatchSourceFileSystemObject?
    nonisolated(unsafe) private var timer: Timer?
    nonisolated(unsafe) private var aboveCheck: Timer?
    nonisolated(unsafe) private var closeObserver: NSObjectProtocol?
    private var bound: Bound?
    private var filter: RefreshFilter?
    /// Tree view's expanded folders the stream counts, nearest the top first
    /// (nil: all below, or only the folder's own entries).
    private(set) var watchedFolders: [String]?
    private var stale = false
    private var generation = 0
    var blocked: () -> Bool = { false }
    var changed: () -> Void = {}
    // The registration boundary, replaceable by tests: an errno to fail with.
    var failRegistration: (String) -> Int32 = { _ in 0 }
    // The folder above's open, replaceable by tests: an errno to fail with.
    var failParent: (String) -> Int32 = { _ in 0 }
    // A stream started before the listing (armWatch) that rebuildWatches has
    // not yet bound again.
    var preArmed = false
    var count: Int { (stream == nil ? 0 : 1) + (parent == nil ? 0 : 1) }
    /// Whether the stream takes everything below the folder (Flat View's
    /// subfolders, Tree view's expanded folders).
    var watchesBelow: Bool { stream != nil && bound?.subtree == true }
    deinit {
        timer?.invalidate()
        aboveCheck?.invalidate()
        if let stream { Self.release(stream) }
        parent?.cancel()
        if let closeObserver { NotificationCenter.default.removeObserver(closeObserver) }
    }
    nonisolated private static func release(_ stream: FSEventStreamRef) {
        FSEventStreamStop(stream)
        FSEventStreamInvalidate(stream)
        FSEventStreamRelease(stream)
    }
    func observeClose(_ window: NSWindow?, _ closed: @escaping @MainActor () -> Void) {
        if let closeObserver { NotificationCenter.default.removeObserver(closeObserver) }
        closeObserver = NotificationCenter.default.addObserver(
            forName: NSWindow.willCloseNotification,
            object: window, queue: .main
        ) { _ in MainActor.assumeIsolated { closed() } }
    }
    func stop() {
        generation += 1
        timer?.invalidate()
        timer = nil
        // Another location, or none: a slow refresh of the last sets no wait.
        lastRefresh = 0
        bound = nil
        filter = nil
        watchedFolders = nil
        stale = false
        if let stream { Self.release(stream) }
        stream = nil
        parent?.cancel()
        parent = nil
        aboveCheck?.invalidate()
        aboveCheck = nil
    }
    func arrived(_ token: Int) {
        if token == generation { schedule() }
    }
    // How long the last refresh took. Under changes that never stop, the next
    // waits at least as long: a slow listing leaves the window at least half
    // its time.
    private var lastRefresh = 0.0
    func schedule() {
        guard timer == nil else { return }
        let token = generation
        let pending = Timer(
            timeInterval: max(Double(ZPF_REFRESH_WAIT_MS) / 1000, lastRefresh), repeats: false
        ) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self, token == self.generation else { return }
                self.timer = nil
                if self.blocked() {
                    self.schedule()
                } else {
                    let started = ProcessInfo.processInfo.systemUptime
                    self.changed()
                    self.lastRefresh = ProcessInfo.processInfo.systemUptime - started
                    // A change seen while it ran (its listing's window, an
                    // archive's open) set the next refresh by the wait before
                    // it: it waits from now instead, as long as this one took.
                    if let seen = self.timer {
                        seen.invalidate()
                        self.timer = nil
                        self.schedule()
                    }
                }
            }
        }
        timer = pending
        RunLoop.main.add(pending, forMode: .common)
        RunLoop.main.add(pending, forMode: .modalPanel)
    }
    // FSEvents names paths on the data volume in their firmlinked form
    // (/private/tmp, not /System/Volumes/Data/private/tmp).
    private static func firmlinked(_ canonical: String) -> String {
        let data = "/System/Volumes/Data"
        guard canonical.hasPrefix(data + "/") else { return canonical }
        let short = String(canonical.dropFirst(data.count))
        var long = stat(), firmlink = stat()
        guard systemCall(canonical, failed: -1, { stat($0, &long) }) == 0,
            systemCall(short, failed: -1, { stat($0, &firmlink) }) == 0, long.st_dev == firmlink.st_dev,
            long.st_ino == firmlink.st_ino
        else { return canonical }
        return short
    }
    // Keeps the stream already watching the folder path names now (as
    // realpath resolves it: a symbolic link pointed elsewhere, or a folder
    // renamed in case only, is watched again), so nothing that happens
    // meanwhile is missed, with a pending refresh; otherwise starts one there.
    // When entry is given, only that entry of path counts; with subtree,
    // anything below path does. A path that could not be watched is tried
    // again at the next call, and so is a folder above that could not be
    // watched (said as the failure, the stream kept). With listAgain, a stream
    // started anew refreshes once, for what it did not see; one started anew
    // for the same folder keeps a refresh pending, and the wait.
    /// folders: with subtree, Tree view's expanded folders, the only ones
    /// below path whose entries count.
    func bind(
        _ path: String, entry: String?, subtree: Bool, folders: [String]? = nil, listAgain: Bool = false
    ) -> Failure? {
        let injected = failRegistration(path)
        let resolved = injected == 0 ? systemCall(path, failed: nil, { realpath($0, nil) }) : nil
        let error = injected != 0 ? injected : errno
        guard let resolved else {
            stop()
            return Failure(path: path, reason: systemErrorText(error))
        }
        // FSEvents reports paths as realpath gives them: symbolic links
        // resolved and names as stored.
        let canonical = Self.firmlinked(String(cString: resolved))
        free(resolved)
        let next = Bound(path: path, entry: entry, subtree: subtree, canonical: canonical)
        if next == bound, stream != nil, !stale {
            filter?.folders = folders.map(Set.init)
            watchedFolders = folders
            return parent == nil ? watchParent(of: canonical) : nil
        }
        // The same folder, its coverage changed (Tree view) or its folder
        // above gone stale.
        let same = bound?.path == path && bound?.entry == entry && bound?.canonical == canonical
        let pending = same && timer != nil, wait = lastRefresh
        stop()
        if same { lastRefresh = wait }
        bound = next
        let filter = RefreshFilter(
            watch: self, generation: generation, root: Array(canonical.utf8), entry: entry, subtree: subtree)
        filter.folders = folders.map(Set.init)
        self.filter = filter
        watchedFolders = folders
        let created = withExtendedLifetime(filter) { () -> FSEventStreamRef? in
            var context = FSEventStreamContext(
                version: 0, info: Unmanaged.passUnretained(filter).toOpaque(),
                retain: { info in
                    guard let info else { return nil }
                    _ = Unmanaged<RefreshFilter>.fromOpaque(info).retain()
                    return info
                },
                release: { info in
                    guard let info else { return }
                    Unmanaged<RefreshFilter>.fromOpaque(info).release()
                },
                copyDescription: nil)
            let flags = kFSEventStreamCreateFlagFileEvents | kFSEventStreamCreateFlagNoDefer
            return FSEventStreamCreate(
                kCFAllocatorDefault, refreshEvents, &context, [canonical] as CFArray,
                FSEventStreamEventId(kFSEventStreamEventIdSinceNow), latency, FSEventStreamCreateFlags(flags))
        }
        guard let created else {
            return Failure(path: path, reason: L("The system did not start watching it"))
        }
        FSEventStreamSetDispatchQueue(created, DispatchQueue.main)
        guard FSEventStreamStart(created) else {
            FSEventStreamInvalidate(created)
            FSEventStreamRelease(created)
            return Failure(path: path, reason: L("The system did not start watching it"))
        }
        stream = created
        let lost = watchParent(of: canonical)
        if listAgain || pending { schedule() }
        return lost
    }
    // The folder above adds what 7zFM does not watch: the location renamed,
    // removed or unmounted with it, which its stream does not report; and,
    // as 7zFM checks its notification each second, whether its path still
    // names it: a folder further up renamed or moved, which neither reports.
    // One that cannot be opened is said, with the reason; the stream still
    // watches the location as 7zFM watches its folder.
    // ponytail: a check of the path each second, not FSEvents' WatchRoot,
    // which holds a descriptor per level of the path (the product rules:
    // never one per directory level); such a move is seen up to a second
    // late, and a folder on a network volume is asked for each second.
    private func watchParent(of canonical: String) -> Failure? {
        let above = (canonical as NSString).deletingLastPathComponent
        guard above != canonical, !above.isEmpty else { return nil }
        let injected = failParent(above)
        let fd = injected == 0 ? systemCall(above, failed: -1) { Darwin.open($0, O_EVTONLY | O_CLOEXEC) } : -1
        let error = injected != 0 ? injected : errno
        guard fd >= 0 else { return Failure(path: above, reason: systemErrorText(error)) }
        var held = stat()
        guard fstat(fd, &held) == 0 else {
            let error = errno
            Darwin.close(fd)
            return Failure(path: above, reason: systemErrorText(error))
        }
        let identity = (held.st_dev, held.st_ino)
        let source = DispatchSource.makeFileSystemObjectSource(
            fileDescriptor: fd, eventMask: [.delete, .rename, .revoke], queue: .main)
        let token = generation
        source.setEventHandler { [weak self] in
            MainActor.assumeIsolated {
                guard let self, self.generation == token else { return }
                // The descriptor no longer names the folder above.
                self.stale = true
                self.schedule()
            }
        }
        source.setCancelHandler { Darwin.close(fd) }
        parent = source
        source.resume()
        let check = Timer(timeInterval: 1, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self, self.generation == token, !self.stale else { return }
                var named = stat()
                if systemCall(above, failed: -1, { stat($0, &named) }) == 0, named.st_dev == identity.0,
                    named.st_ino == identity.1
                {
                    return
                }
                // The path above names another folder, or none.
                self.stale = true
                self.schedule()
            }
        }
        check.tolerance = 0.5
        aboveCheck = check
        RunLoop.main.add(check, forMode: .common)
        return nil
    }
}

@MainActor extension PaneController {
    var refreshBlocked: Bool {
        navigating || refreshing || nameEdit != nil || ProgressController.hasActiveWork
            || NSApp.modalWindow != nil || NSApp.windows.contains { $0.attachedSheet != nil }
    }
    func loadAutoRefresh() {
        var on: Int64 = 1
        let code = zpf_refresh_setting(zpfm_settings_get, &on)
        autoRefresh = on != 0
        refreshSettingsWarning =
            code == ZPFM_OK
            ? "" : frontendText(ZPF_FRONTEND_TEXT_REFRESH_SETTING, resultText(code))
        rebuildWatches()
    }
    /// Watches the folder request will show before it is listed, as
    /// upstream's CFSFolder::Init sets its notification before LoadItems, so
    /// that a change made meanwhile is seen; rebuildWatches sets it
    /// again for the folder reached, and keeps it when it is the same.
    func armWatch(for request: RouteRequest) {
        // A target that cannot be read is said by rebuildWatches, after the
        // listing.
        guard autoRefresh, !refreshClosed, let target = (try? route?.watch(request)) ?? nil else { return }
        let subtree = request.flat.disk && (try? route?.readsArchive(request)) == false && target.entry == nil
        _ = refreshWatch.bind(target.path, entry: target.entry, subtree: subtree)
        refreshWatch.preArmed = true
    }
    /// Before a Tree view expansion lists folders, as armWatch before a
    /// listing: the stream takes everything below the folder while it runs,
    /// so that a change made in a folder as it is first read is seen;
    /// rebuildWatches narrows it to the expanded folders after.
    /// ponytail: one stream, nothing held per folder; a change anywhere
    /// below during the expansion lists the tree once more after it.
    func armExpansion() {
        // A target that cannot be read is said by rebuildWatches, after the
        // expansion.
        guard autoRefresh, !refreshClosed, treeShown, !flatView, let target = (try? route?.watch()) ?? nil,
            target.entry == nil, target.path == path, (try? filesystemDirectory) != nil
        else { return }
        _ = refreshWatch.bind(target.path, entry: nil, subtree: true)
    }
    func rebuildWatches() {
        // A stream set before the listing for another folder (a move that
        // failed, or reached another folder than the one asked for) saw
        // nothing of this one meanwhile: it is listed again once.
        let armed = refreshWatch.preArmed
        refreshWatch.preArmed = false
        refreshWatchWarning = ""
        guard autoRefresh, folder != nil, !refreshClosed else {
            refreshWatch.stop()
            displayRefreshWarning()
            return
        }
        // Volumes are not watched and nothing is said, as 7zFM's drives
        // folder (it has no change notification); Refresh lists them again.
        if path == "zpfm:volumes" {
            refreshWatch.stop()
            displayRefreshWarning()
            return
        }
        // 7zFM watches the folder it shows, not each entry; Flat View watches
        // its subfolders too, Tree view its expanded folders. An archive is
        // watched through its file, and a location that has gone from the
        // nearest folder above it that exists (zpf_route_watch).
        let watched: (path: String, entry: String?)?
        do { watched = try route?.watch() } catch {
            refreshWatch.stop()
            refreshWatchWarning = frontendText(ZPF_FRONTEND_TEXT_WATCH, path, errorText(error))
            displayRefreshWarning()
            return
        }
        guard let target = watched else {
            refreshWatch.stop()
            displayRefreshWarning()
            return
        }
        let physical = target.path
        // A provider that cannot be read leaves the folder unwatched, saying why.
        let disk: Bool
        do { disk = try filesystemDirectory != nil } catch {
            refreshWatch.stop()
            refreshWatchWarning = frontendText(ZPF_FRONTEND_TEXT_WATCH, path, errorText(error))
            displayRefreshWarning()
            return
        }
        // Flat View's subfolders are under the one stream too, and so are
        // Tree view's expanded folders, whose entries alone count there
        // (zpf_watch_subfolders).
        var folders: [String]?
        if treeShown && !flatView && disk {
            do { folders = try folder?.watchedSubfolders() } catch {
                refreshWatchWarning = frontendText(ZPF_FRONTEND_TEXT_WATCH, path, errorText(error))
            }
        }
        let below = flatView || folders?.isEmpty == false
        let subtree = below && disk && target.entry == nil && physical == path
        if let failure = refreshWatch.bind(
            physical, entry: target.entry, subtree: subtree, folders: subtree && !flatView ? folders : nil,
            listAgain: armed)
        {
            refreshWatchWarning = frontendText(ZPF_FRONTEND_TEXT_WATCH, failure.path, failure.reason)
        }
        displayRefreshWarning()
    }
    var refreshWarning: String {
        [staleWarning, refreshSettingsWarning, refreshWatchWarning].filter { !$0.isEmpty }.joined(
            separator: " ")
    }
    /// A selection that cannot be read (out of memory: the selection sizes
    /// its reads) is said in the status line, as the other projections say
    /// it, and 7zpfm goes on.
    func displayRefreshWarning() {
        guard refreshWarning.isEmpty else { return showError(refreshWarning) }
        do { try syncSelection() } catch { showError(L("Cannot select: %1", errorText(error))) }
    }
    func closeRefresh() {
        refreshClosed = true
        refreshWatch.stop()
    }
    /// Refresh, as upstream's RefreshListCtrl_SaveFocused: the folder opened
    /// again from its sources, its marks and focus kept by name, or the focus
    /// at its place (zpf_display_save). After a change made in this pane,
    /// focus (an item's NAME) is focused and selected instead (marked outside
    /// alternative selection mode), and created (Create Folder, Create File)
    /// drops the marks outside that mode (zpf_display_change).
    /// Lists the pane again with the item a change leaves focused; one that
    /// cannot be worked out (out of memory) is said once the pane is listed.
    func refreshSnapshot(focusing focus: () throws -> String?, created: Bool = false) {
        do { refreshSnapshot(focus: try focus(), created: created) } catch {
            refreshSnapshot(created: created)
            showError(errorText(error))
        }
    }
    @discardableResult func refreshSnapshot(focus: String? = nil, created: Bool = false) -> Bool {
        refreshFailure = nil
        guard let folder, !path.isEmpty, !navigating, !refreshing else { return false }
        refreshing = true
        defer {
            refreshing = false
            rebuildWatches()
        }
        do {
            // The state is staged on the replacement before publishing it. A
            // cancelled/failed reopen leaves every old row and mark intact. A
            // folder on disk that can no longer be listed shows no rows, with
            // the reason.
            let state = try folder.displayState()
            let alternative = table.alternativeSelection
            if focus != nil || created {
                try state.change(focus: focus, clear: created && !alternative, alternative: alternative)
            }
            try move(.refresh(flat: flatSettings), shown: path, state: state)
            refreshCount += 1
            return true
        } catch let error where NativeOpenFailure.cancelled(error) {
            // Cancel in the listing's window, or the open's password question:
            // the pane stays as it was, and nothing is said in a box. An
            // archive shown that has changed since it was listed was not
            // listed again: its rows are said stale in the status line. One
            // whose source cannot be read is said so, with the reason.
            do {
                guard try filesystemDirectory == nil, try !operationSourceCurrent else { return true }
                staleWarning = frontendText(
                    ZPF_FRONTEND_TEXT_REFRESH_STALE,
                    resultText(ZPFM_ERR_CHANGED))
            } catch let unread {
                staleWarning = frontendText(ZPF_FRONTEND_TEXT_REFRESH_STALE, errorText(unread))
            }
            refreshFailure = error
            return false
        } catch {
            staleWarning = frontendText(
                ZPF_FRONTEND_TEXT_REFRESH_STALE,
                errorText(error))
            refreshFailure = error
            return false
        }
    }
    /// Refresh (Command-R): a listing that fails is said in a box, as
    /// upstream's OnReload says it, in the words an open says it
    /// (zpf_open_failure_text); the rows stay, the status line saying they are
    /// stale. A plan's listing names focus, focused and selected, alone when
    /// created.
    func reload(focus: String? = nil, created: Bool = false) {
        guard !refreshSnapshot(focus: focus, created: created), let failure = refreshFailure else { return }
        let said =
            (failure as? EngineError).map { error in
                engineWords([path, error.detail]) { text in
                    coreText {
                        zpf_open_failure_text(
                            ZPF_OPEN_STEP_NAVIGATE, ZPFM_OPEN_DEFAULT, error.code, text[0], text[1], $0, $1,
                            $2, $3)
                    }
                }
            } ?? errorText(failure)
        if !said.isEmpty { NativeStart.error(frontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED), said) }
    }
}

@MainActor extension BrowserController {
    /// As upstream's menu item, the choice applies to every pane until 7zpfm
    /// closes; one that cannot be saved is said.
    @objc func toggleAutoRefresh() {
        let enabled = !active.autoRefresh
        let code = zpf_refresh_setting_save(zpfm_settings_set, enabled ? 1 : 0)
        for pane in panes {
            pane.autoRefresh = enabled
            pane.refreshSettingsWarning = ""
            pane.rebuildWatches()
            if enabled && pane.folder != nil { pane.refreshWatch.schedule() }
        }
        if code != ZPFM_OK {
            active.showError(displayNotSaved("", code))
        }
    }
}

// What the scenario adapter waits on before it reads what a command left
// (as the project's tests describe the frontend adapters); the application
// itself reads only the latency.
@MainActor extension NativeRefreshWatch {
    /// How long the stream holds back a change after one it has delivered.
    var latency: CFTimeInterval { 0.05 }
    /// The newest event the stream has delivered (0 without a stream).
    var delivered: FSEventStreamEventId { stream.map { FSEventStreamGetLatestEventId($0) } ?? 0 }
    /// A change has been seen and its refresh has not run yet.
    var due: Bool { timer != nil }
}
