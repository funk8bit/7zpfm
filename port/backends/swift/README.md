# macOS Swift/AppKit backend

See [building](../../../docs/build.md), [architecture](../../../docs/architecture.md)
and [current limits](../../../docs/limitations.md). The root product target is
`zpf_swift_app`.

Swift declarations are imported from the canonical flat C ABI. The product links
all engine objects into one executable. The bundle carries the approved press icon,
merged catalogue/identity manifest, toolbar resources and verbatim licence notices.

The backend includes native panes and selection, archive/file operations, retained
external consumers, Options, language selection, Services/Launch Services, clipboard,
drag/drop and Dock progress/Trash mapping. Unsupported capabilities remain explicit;
see the current limitations document.

Configured View/Edit/Diff applications accept native .app bundles or executable
commands. New-instance arguments and two-document Diff must be supported by the
chosen application. A copy is kept for recovery after Keep Recovery, or when it
cannot be read back or written back; a copy no program received is removed.
