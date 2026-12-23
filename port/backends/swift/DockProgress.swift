import AppKit
import CZpfm
import Zpfm

/// The Dock's progress over the core's leases (zpfm_taskbar.h), one per
/// operation window: the newest shows, and ending it brings back the one
/// before. Paused shows orange and after errors red, as upstream's taskbar
/// shows them (TBPF_PAUSED, TBPF_ERROR).
@MainActor final class NativeDockProgress {
    struct State: Equatable {
        let percent: Int64
        let paused: Bool
        let errors: Bool
    }
    static let shared = NativeDockProgress()
    private let tile = NativeDockProgressView(frame: NSRect(x: 0, y: 0, width: 128, height: 128))
    private var shown: Int64 = -1
    private(set) var current: State?
    /// A seam, nil until a test sets it: the result a set fails with before
    /// the core is asked.
    static var setFailure: Int64?
    /// The lease's entry is small and has to be had: a set the core has no
    /// memory for ends 7zpfm (outOfMemoryExit), where the operation would run
    /// on with nothing on the Dock.
    func update(_ lease: Int64, percent: Int64, paused: Bool, errors: Bool = false, ended: Bool) {
        if ended {
            remove(lease)
            return
        }
        let set =
            Self.setFailure
            ?? zpf_taskbar_set(lease, percent < 0 ? -1 : percent, paused ? 1 : 0, errors ? 1 : 0)
        if set == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        render()
    }
    func remove(_ lease: Int64) {
        _ = zpf_taskbar_release(lease)
        render()
    }
    /// At termination: nothing is left on the Dock tile.
    func reset() {
        current = nil
        NSApp.dockTile.contentView = nil
        NSApp.dockTile.display()
    }
    private func render() {
        var state = ZpfTaskbarState()
        state.struct_size = Int64(MemoryLayout<ZpfTaskbarState>.size)
        guard zpf_taskbar_get(&state) == 0, state.revision != shown else { return }
        shown = state.revision
        guard state.visible != 0 else {
            current = nil
            NSApp.dockTile.contentView = nil
            NSApp.dockTile.display()
            return
        }
        let now = State(percent: state.percent, paused: state.paused != 0, errors: state.errors != 0)
        current = now
        tile.state = now
        NSApp.dockTile.contentView = tile
        tile.needsDisplay = true
        NSApp.dockTile.display()
    }
}

/// An operation window's lease. It is small and has to be had: one the core
/// cannot give ends 7zpfm (outOfMemoryExit), where the window would show
/// nothing on the Dock.
final class NativeDockLease {
    /// A seam, nil until a test sets it: the result the lease fails with
    /// before the core is asked.
    nonisolated(unsafe) static var failure: Int64?
    let id: Int64 = {
        let lease = NativeDockLease.failure ?? zpf_taskbar_lease()
        if lease <= 0 { outOfMemoryExit() }
        return lease
    }()
    deinit {
        let released = id
        DispatchQueue.main.async { NativeDockProgress.shared.remove(released) }
    }
}

@MainActor final class NativeDockProgressView: NSView {
    var state = NativeDockProgress.State(percent: 0, paused: false, errors: false)
    override func draw(_ dirtyRect: NSRect) {
        NSApp.applicationIconImage?.draw(in: bounds)
        let track = NSRect(x: 8, y: 8, width: bounds.width - 16, height: 18)
        NSColor.black.withAlphaComponent(0.8).setFill()
        NSBezierPath(roundedRect: track, xRadius: 5, yRadius: 5).fill()
        let fill = NSRect(
            x: track.minX + 3, y: track.minY + 3,
            width: (track.width - 6) * Double(state.percent) / 100, height: 12)
        // As upstream's SetTaskbarProgressState: paused first, then errors.
        (state.paused ? NSColor.systemOrange : state.errors ? NSColor.systemRed : NSColor.systemBlue)
            .setFill()
        NSBezierPath(roundedRect: fill, xRadius: 3, yRadius: 3).fill()
    }
}
