# Architecture

The root CMake project builds one platform application. `port/core/` combines
portable adapters, operation workers and UI-independent presentation models with
the exact source drop in `vendor/7zip/`. `port/build/core_sources.cmake` selects the
compilation closure. Object linking retains all handler and codec registrations.
The standalone engine shared library (`cmake -S port`) is a development target,
never a shipped engine or plugin system.

`port/core/` keeps its files in four folders by kind, each file in the first
whose description fits what it is for:

- `upstream/`: it exists for upstream's code: it stands in for an upstream
  source, is forced into upstream's sources, holds hooks written for a patch
  hunk, feeds upstream's tables, or is upstream's own source kept unchanged.
- `os/`: a system facility for the rest of the core: the edges for names (the
  system's and upstream's strings, below), native file primitives, folder
  walks, mount tables, quarantine, system-call results, the fatal exit when a
  small allocation fails and the shared Linux layer.
- `ops/`: the work of an operation or of the root interface: the context,
  folders and their providers; reading, writing, copying, staging, checking or
  deleting the user's files and archives; a worker's threads, stages and end,
  and what those share; and the entry points' exception barrier.
- `models/`: what a frontend shows, asks, keeps or says, without doing that
  work: dialog, panel and list models, wording and translation, commands, the
  command line, settings and their stores.

Their includes are relative (`"../os/os_edge.hpp"`). The patched upstream
copies find the port's hook headers through `-iquote port/core`, by their kind
folder (`"upstream/agent_hooks.hpp"`, `"os/native_io.hpp"`).

Upstream files compile unchanged wherever possible. The port adapts them in
this order of preference:

- **Shims:** port declarations and definitions that upstream expects from a
  Windows build. `port/core/upstream/zpf_winshim.h` (force-included into C++ engine
  sources) declares the missing Win32 types; `win_resources_zpfm.cpp` stands in
  for the resource and module calls of `ArchiveFolderOpen.cpp`. `Alloc_zpfm.c`
  and `Threads_zpfm.cpp` include the unchanged upstream C files and replace or
  route single functions.
- **Per-source compile definitions:** `LoadCodecs.cpp` and `ArchiveExports.cpp`
  both define `RegisterArc()`, because upstream never links them together. Each
  is compiled with its own name, and `register_arc_zpfm.cpp` feeds both tables.
- **Patches:** `port/patches/<vendor path>.patch` holds the changes for an
  upstream file that needs them; that folder is the list (the agent, the
  archive handlers, the extract and update callbacks, streams, coders and
  crypto among them; `gen_core_sources.py` marks each such entry
  `# patched`). Each patch pins the upstream file's
  SHA-256 and gives a reason for each hunk. The build applies it with exact
  context to a copy in the build tree. Hunks are kept to single calls where
  possible; the logic lives in port hook files (`agent_hooks_zpfm.cpp`,
  `file_stream_hooks.hpp`). A correction that needs upstream's own types,
  such as the 7z repack's waiter for its decoder thread, stays in its hunk.
- **Port-owned rewrites:** `WorkDir_zpfm.cpp`, `ZipRegistry_zpfm.cpp` and
  `PanelSort_zpfm.cpp` replace upstream files that cannot compile here or whose
  POSIX behaviour the port replaces. `core_sources.cmake` selects them.

Upstream defects that the port corrects are listed in
[upstream-fixes.md](upstream-fixes.md).

`port/abi/` is the internal flat C boundary. Opaque handles, UTF-8 strings and tagged
properties keep upstream COM, UString, PROPVARIANT, wchar_t and toolkit objects
inside their owning component. Component versions are checked when a frontend
compiles; capability bits report only support that varies at run time. Text
results are copied into caller buffers.
Its root holds the dynamic interface (`zpfm.h`, `zpfm_settings.h`,
`zpfm_layout.h` and the export list); every static extension, the dialog
models included, sits in its feature's folder (`archive/`, `extract/`,
`progress/`, `replace/` and the others), which also declares its text
functions ([abi.md](abi.md)).
Inside 7zpfm a name or a path is text: UTF-8, the form of upstream's UString. A
Linux name is bytes and need not be UTF-8: in its text each byte that does not
start a UTF-8 character is upstream's escape character, U+EF80 + (byte - 0x80),
and a name that holds one of U+EF80..U+EFFF itself has three, one per byte, as
upstream's `fs2us` maps a name (macOS names are UTF-8). Only the operating
system's edge converts: `port/core/os/os_edge.hpp` for the core's calls that take or
give a name (the system's path calls, `std::filesystem`, the environment, folder
listings), `port/core/os/ustring_text.hpp` for upstream's strings, and
`port/backends/linux/os_names.h` for the Linux frontends' own calls (Qt's
`port/backends/qt/os_names.h` gives them in Qt's strings). The Swift
frontend makes a path's file URL with `fileURL`
(`port/backends/swift/Zpfm.swift`), from the path's bytes: Foundation's own
URL of a path spells a composed letter decomposed ("é" as "e" and U+0301),
and so would what is shown, made or handed on from it. A path the system
hands the frontend (a document to open, a service's or a pasteboard's file,
a drop, a chooser's answer) may be spelled so as well: `storedPath`, beside
it, asks the file system for each name as its folder stores it. Files that hold
paths (the mount table, the Trash's records, URI lists, `user-dirs.dirs`) are
converted where they are read; descript.ion keeps names as bytes, read and
written as upstream reads and writes them; a desktop file, which holds UTF-8,
does not name a path that is not. A link's target is copied as its bytes.
The C interface and the frontends see text only.
The edge also reaches paths of any length. The system refuses a whole path of
PATH_MAX bytes or more (1,024 on macOS, 4,096 on Linux); a call it refuses for
that is made again with the path's folders opened in parts shorter than
PATH_MAX, each relative to the one before, and the call made relative to the
last folder on the last name, so its flags keep their meaning (`zpf::os::sys`,
which takes the system's bytes). Upstream's file primitives (`FileDir.cpp`,
`FileFind.cpp`, `FileIO.cpp`, `FileLink.cpp`, `ArchiveExtractCallback.cpp`)
are compiled unchanged with `port/core/upstream/vendor_os.h` forced in, which makes
their path calls through the same edge.
Sorting passes materialized order vectors. Retained operation identities preserve
handler/member/parent context across nested and Flat views and asynchronous work.
See [ABI contracts](abi.md) for ownership and extension rules.

`port/specs/` holds the shared About text and the command table generated from the
upstream menu resource.
`port/backends/qt/` supplies Linux windows, menus and KDE integration;
`port/backends/swift/` supplies native AppKit windows and document/service routing.
What every Linux frontend needs and no toolkit provides is the shared Linux
layer: core code behind the C interface (`port/abi/linux/`, compiled into the
Linux build only) for the freedesktop Trash, other programs and mail, desktop
registration and Dolphin's service menus, clipboard and drag formats and KDE's
Ark drag protocol, and, in `port/backends/linux/`, the engine loader and the
toolkit-free frontend code every Linux frontend shares: the calls at the
system's edge, Auto Refresh's inotify watch with its limit and its words, the
free-space reads off the window's thread, the sized read of a core text and
an operation's worker thread (its flags, its start and its schedule scope). A
toolkit keeps its event loop and its D-Bus binding, watches the inotify
descriptor and posts the reads' ends in its own loop, and converts to its own
strings.
Workers publish progress; toolkit adapters own event loops and widgets. Unsupported
native mappings remain visibly absent or disabled.

`port/core/ops/io_buffer.hpp` provides exclusive, lazy 64 KiB scratch-buffer leases
with bounded idle retention. No pool lock spans I/O, callback dispatch or traversal.
Directory-name storage is separate dynamic metadata. See its implementation for
retention details.

Extraction and filesystem copies do not sync files individually, replacements
included: an overwrite is explicitly authorized and the source remains. Each written
filesystem is flushed once (`syncfs` on Linux, `fsync_volume_np` on macOS) before
the operation reports success and before a move deletes its sources; a failed flush
fails the operation.
