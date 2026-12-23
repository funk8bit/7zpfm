# Linux Qt dependency modes

Build from one source tree against the chosen distribution's installed Qt Widgets
and DBus development packages, CMake, Python 3 and a C/C++ compiler.
Qt and KDE libraries are external system dependencies and are never bundled.
Install the matching Qt translation resources for localized toolkit file dialogs
and other toolkit text. The application supplies its own eleven machine translation catalogues,
including its standard buttons;
Qt's `qtbase` catalogues come from the distribution's Qt translation package.
The application has no linked KIO dependency.

Select the dependency mode explicitly:

```
cmake -S . -B build-qt-release -DCMAKE_BUILD_TYPE=Release -DZPF_QT_MODE=pre-6.11
cmake --build build-qt-release --target zpf_fm_qt -j 4
```

Use `-DZPF_QT_MODE=6.11+` for Qt 6.11 or later. The default `auto` selects by the
Qt version CMake discovers. Explicit mismatches fail configuration. The older mode
requires Qt >=6.2.4 and <6.11; 6.2.4 is the minimum. The current mode's download
is built against a Qt 6.11.3 SDK and requires Qt 6.11 or later.
API guards retain the per-dialog renderer option at Qt 6.6 and later.
Use a fresh build tree when changing dependency installations. The product is
`build-qt-release/qt/7zpfm`, with its translations compiled in.

Qt 6.2.4 on Wayland can report that requestActivate is unsupported. Qt's public
interface for asking for a Wayland activation token came with Qt 6.5, so the
pre-6.11 download gives a program it starts none on Wayland (`DIVERGENCES.md`).

Each binary download has one executable with its translations compiled in,
desktop/icons and verbatim licence notices. Source is available separately from
the matching revision linked on the GitHub release page; users do not need it to
install or run the application. Both Qt downloads need glibc 2.38 or later and
the GCC 12 or later C++ runtime (`GLIBCXX_3.4.30`, `CXXABI_1.3.13`). Older Qt
does not lower these, so Ubuntu 22.04 (Qt 6.2.4, glibc 2.35) and Debian 12
cannot run either download.

Linux builds move items to the freedesktop Trash with the core's own code
(`zpf_trash_move`, `port/abi/linux/zpfm_linux_trash.h`), which writes the
URL-encoded restore metadata before a no-overwrite move, instead of using
QFile::moveToTrash. Qt 6.2.4, 6.11.2 and 6.12.0 all mishandle collisions or
metadata, and 6.11.2 and 6.12.0 overwrite a Trash
payload that has no metadata. This also preserves symbolic links themselves. On
a filesystem without an exclusive rename (some NFS and FUSE mounts) a file is
linked to its Trash name and then unlinked, and a folder renamed once its Trash
name is found free. If permissions or unsafe Trash folder links prevent the
move, the operation says why and leaves the original in place; it never falls
back to permanent deletion.

## Known compatible distributions

Each download is known to run on each system listed for it. The Ubuntu and
Debian releases are the oldest supported ones that can run each download.

| Download | Distribution | glibc | Qt |
|---|---|---|---|
| Qt 6.11+ | CachyOS (with the Qt it was built against) | 2.44 | 6.11.3 |
| Qt 6.11+ | Ubuntu 26.10 | 2.44 | 6.11.2 |
| Qt 6.11+ | Debian "forky" | 2.43 | 6.11.2 |
| pre-6.11 | Ubuntu 24.04 LTS | 2.39 | 6.4.2 |
| pre-6.11 | Ubuntu 26.04 LTS | 2.43 | 6.10.2 |
| pre-6.11 | Debian 13 (trixie) | 2.41 | 6.8.2 |

Of the Ubuntu releases and stable Debian, only Ubuntu 26.10 provided Qt 6.11 in
December 2026; the others need the pre-6.11 download. No Ubuntu or Debian
release that meets the glibc floor ships a Qt older than 6.4.2.
