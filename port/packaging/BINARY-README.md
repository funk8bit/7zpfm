# 7zpfm

7zpfm is a file manager using the 7-Zip 26.06 archive engine.

On macOS, drag `7zpfm.app` to Applications. If installing from a disk image,
wait for copying to finish, then eject the disk. The application is Universal,
with Apple Silicon and Intel support. See the release notes for supported systems.

On Linux, extract the archive and run `7zpfm/bin/7zpfm`. Translations are built
into the executable. Keep its desktop resources and licence notices with it.
There are two Qt downloads and a GTK download. With a Qt download, Qt and other
system libraries are supplied by the system. Choose the Qt 6.11+ download if
your distribution provides Qt 6.11 or later (known to run on CachyOS, Ubuntu
26.10 and Debian "forky"), otherwise the pre-6.11 download (known to run on
Ubuntu 24.04 and 26.04 LTS and Debian 13). The GTK download uses the system's
GTK 4.14 or later and other system libraries (known to run on Ubuntu 24.04 and
26.04 LTS, Ubuntu 26.10, Debian 13 and Debian "forky"). All three need glibc
2.38 or later, so Ubuntu 22.04 and Debian 12 are not supported. See the release
notes for the exact runtime requirements of your download.

Choose the interface language in Options > Language, then restart. English,
Arabic, Spanish, German, Italian, French, Japanese, Korean, Simplified and
Traditional Chinese, and Brazilian and European Portuguese are included. The
eleven non-English catalogues are machine translations and have not had human
linguistic review.
With a Qt download, also install your distribution's matching Qt translation
package for toolkit file dialogs and other system text. With the GTK download,
file dialogs and other GTK text come from the system's GTK and follow the
system language. macOS system controls follow the system language.

## Source and licence

Source code is available separately on [GitHub](https://github.com/funk8bit/7zpfm).
The [release page](https://github.com/funk8bit/7zpfm/releases) identifies the exact
source revision for each binary, including build scripts and required resources.
Downloading source is optional when installing or running the application.

7-Zip 26.06, Copyright (C) 1999–2026 Igor Pavlov. The portable additions are
licensed under LGPL-2.1-or-later. There is no warranty. Full LGPL/BSD terms and
the verbatim unRAR restriction are included in `notices/` (inside
`7zpfm.app/Contents/Resources/` on macOS). The macOS package also includes the
licence for its Swift compatibility runtime.

RAR support is reading only. The unRAR code may not be used to develop a RAR
(WinRAR) compatible archiver or recreate its proprietary compression algorithm.
You may modify and relink the application, and reverse engineer it to debug
those modifications. Rebuilding does not require the publisher's signing key.
