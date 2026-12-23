# 7zpfm

7zpfm is a file manager for archives and files on macOS and Linux, modelled on
7-Zip File Manager (7zFM) for Windows. It opens archives as folders; creates,
extracts and tests them; computes checksums; and copies, moves and manages files
on disk and inside archives. It is built on the 7-Zip 26.06 engine, linked into
one application with a native interface on each system: AppKit on macOS, and Qt
or GTK on Linux. The Windows code of 7-Zip File Manager is not used: 7zpfm uses
7-Zip's code as an engine, with its own presentation layer above it, so that new
7-Zip releases can be taken in with little change. While it would be possible to
build a graphical front end for 7zpfm on Windows, given the existence of 7zfm
itself this was skipped.

7zpfm aims to behave like 7-Zip File Manager, including how it handles errors.
Its primary target is users familiar with the 7zfm behavior from Windows.
Where it differs on purpose, [Differences from 7-Zip File
Manager](docs/differences.md) sums up each case in a sentence or two, and
[DIVERGENCES.md](DIVERGENCES.md) gives full detail and reasoning.

Please note that bugs may still exist. Exercise caution in use.

![7zpfm on macOS: a folder in the left panel, an open 7z archive in the right](docs/images/macos.png)

| Linux, Qt (KDE) | Linux, GTK |
|---|---|
| ![The Qt version with the same two panels](docs/images/linux-qt.png) | ![The GTK version with the same two panels](docs/images/linux-gtk.png) |

## Features

- Browse folders and archives, archives inside archives included, in one or two
  panels. Besides 7-Zip File Manager's views and its Flat View, a Tree view of
  7zpfm's own expands folders in place.
- Open, extract and test the archive formats the 7-Zip engine reads, among them
  7z, zip, RAR, tar, gzip, bzip2, xz, Zstandard, ISO, DMG, WIM, CAB, RPM and
  disk images. RAR support is read only.
- Create 7z, zip, tar, WIM, gzip, bzip2 and xz archives, with 7-Zip's
  compression settings, password encryption, split volumes and update modes.
- Open, view and edit a file inside an archive with another program; the edited
  file is written back into the archive when you confirm.
- Compute checksums (CRC-32, SHA-256, BLAKE2sp and the others 7-Zip offers),
  and create and test checksum files.
- Copy, move, rename and delete files (to the Trash or permanently), create
  folders, files and links, split and combine files, compare two files with a
  diff program and add comments. Inside an archive, where its format allows,
  rename, delete, create folders and add comments too.
- Copy and move items into and out of archives by dialog, by drag and drop or
  through the clipboard, between the panels and with other applications.
- 7-Zip's actions in Dolphin's menus on Linux and in the Finder's Services on
  macOS, and file associations for archive types.
- The 7-Zip benchmark, folder history, bookmarks and 7-Zip File Manager's
  options.
- An English interface with machine translations into Arabic, Spanish, German,
  Italian, French, Japanese, Korean, Simplified and Traditional Chinese, and
  Brazilian and European Portuguese. Choose a language in Options > Language,
  then restart.
  The translations have not had human linguistic review; the [translation
  documentation](port/i18n/README.md) describes them. Corrections are welcome.
- Archive contents are treated as hostile: see [Security
  approach](#security-approach).

## Downloads and requirements

Each release on the [GitHub release
page](https://github.com/funk8bit/7zpfm/releases) offers the downloads below,
with a `SHA256SUMS` file to check them. Each download holds the application, its
resources and its licence notices, with the translations built into the
executable. Source is not needed to install or run 7zpfm; the release notes name
the source revision each download was built from.

### macOS

`7zpfm-macos.zip` and the disk image `7zpfm.dmg` hold `7zpfm.app`, one universal
application for Apple Silicon (arm64) and Intel (x86_64) Macs. Drag it to
Applications. From the disk image, wait for the copy to finish, then eject the
disk.

The application declares macOS 11.0 as its minimum on both kinds of Mac. It is
known to run on Apple Silicon Macs with macOS 27.2 and on Intel-based Macs with
macOS 15.7.7.

### Linux

There are three downloads for 64-bit x86 (x86-64) Linux. Extract one and run
`7zpfm/bin/7zpfm`; keep its desktop files and licence notices with it. Qt or GTK
and the other libraries come from your distribution.

| Download | Interface | Needs | Known to run on |
|---|---|---|---|
| `7zpfm-linux-x86_64-qt-6.11-plus.tar.gz` | Qt, built against Qt 6.11.3 | Qt 6.11 or later | CachyOS, Ubuntu 26.10 and Debian "forky" (Qt 6.11.2) |
| `7zpfm-linux-x86_64-qt-pre-6.11.tar.gz` | Qt, built against Qt 6.2.4 | Qt 6.2.4 or later | Ubuntu 24.04 LTS (Qt 6.4.2), Debian 13 "trixie" (Qt 6.8.2), Ubuntu 26.04 LTS (Qt 6.10.2) |
| `7zpfm-linux-x86_64-gtk-4.14-plus.tar.gz` | GTK 4 | GTK 4.14 or later | Ubuntu 24.04 LTS (GTK 4.14.5), Debian 13 (GTK 4.18.6), Ubuntu 26.04 LTS (GTK 4.22.4), Ubuntu 26.10 and Debian "forky" (GTK 4.24.1) |

All three also need glibc 2.38 or later and the C++ runtime of GCC 12 or later,
so they do not run on Ubuntu 22.04 or Debian 12. They need only the baseline
x86-64 instruction set. No download is offered for Linux on Arm processors.

[Linux builds](port/packaging/linux-qt.md) has more detail, including each
system's glibc.

Choose the Qt 6.11+ download if your distribution provides Qt 6.11 or later,
otherwise the pre-6.11 download. The two offer the same features, except that on
Wayland the pre-6.11 download cannot bring a program it starts to the front
([Differences](docs/differences.md#commands-and-keys)). With either Qt download,
also install your distribution's Qt translations package, so that Qt's own
dialogs and texts follow your language. With the GTK download, GTK's own texts
follow the system's language.

## Building from source

Run the steps below from the source root, the folder that holds this README.
Every build needs CMake 3.16 or later, Python 3.12 or later and a C and C++17
compiler. Code for x86-64, the Intel half of the macOS application included,
also needs `uasm`, a MASM-syntax assembler, on `PATH` for 7-Zip's assembly
LZMA routines. Arch and CachyOS package it; elsewhere, build it from source as
[Building 7zpfm](docs/build.md#lzma-assembly-and-uasm) describes, or add
`-DZPF_X64_ASM=OFF` to the first command of a build to do without it, with slower
LZMA. The script
`./build.sh [debug|release] [macos|qt|gtk]` wraps the commands below;
[Building 7zpfm](docs/build.md) covers it, the build options, installation and
the rest.

### macOS

Needs Xcode, with its Swift 6 compiler (Xcode 27.2 builds it), and `uasm`.

```sh
cmake -S . -B build-macos-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-macos-release --target zpf_swift_app -j 4
```

The application is `build-macos-release/swift/7zpfm.app`, universal
(arm64 and x86_64) with a minimum of macOS 11.0.

### Linux with Qt

Needs Qt 6.2.4 or later with its Widgets and DBus development files. On Ubuntu
24.04 the packages `build-essential`, `cmake`, `pkg-config`, `python3` and
`qt6-base-dev` provide these and the compiler; `uasm` is built from source.

```sh
cmake -S . -B build-qt-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-qt-release -j 4
```

The application is `build-qt-release/qt/7zpfm`. The build takes its Qt
mode, pre-6.11 or 6.11+, from the Qt it finds; [Linux
builds](port/packaging/linux-qt.md) explains the modes.

### Linux with GTK

Needs GTK 4.14 or later with its development files, `pkg-config` and GLib's
`glib-compile-resources`. On Ubuntu 24.04 the packages `build-essential`,
`cmake`, `pkg-config`, `python3` and `libgtk-4-dev` provide these and the
compiler; `uasm` is built from source.

```sh
cmake -S . -B build-gtk-release -DCMAKE_BUILD_TYPE=Release -DZPF_LINUX_FRONTEND=gtk
cmake --build build-gtk-release -j 4
```

The application is `build-gtk-release/gtk/7zpfm`.

To install a Linux build for your own account, with its desktop entry and icons,
run `cmake --install` with the build folder and `--prefix "$HOME/.local"`, and
put `$HOME/.local/bin` on your `PATH`.

## Documentation

- [Differences from 7-Zip File Manager](docs/differences.md), in brief, and
  [DIVERGENCES.md](DIVERGENCES.md), in full with the reasons
- [User actions](docs/user-actions.md), everything 7zpfm offers and what holds during use
- [Capabilities and limitations](docs/limitations.md)
- [Building 7zpfm](docs/build.md)
- [Linux builds](port/packaging/linux-qt.md)
- [Packaging](docs/packaging.md)
- [Architecture](docs/architecture.md)
- [Tests](tests/README.md), an optional suite: what it checks and how to run it
- [Translations](port/i18n/README.md)
- [Contributing](CONTRIBUTING.md)
- [Changelog](CHANGELOG.md)
- [Licence and notices](LICENSE.md)

## Licence

7zpfm's own code is licensed under LGPL-2.1-or-later. It includes 7-Zip 26.06,
Copyright (C) 1999–2026 Igor Pavlov, under its LGPL and BSD terms and the unRAR
restriction. [LICENSE.md](LICENSE.md) gives the details and links the full
notices, which every download also holds. There is no warranty.

## Security approach

7zpfm treats archive contents, names, metadata and comments as hostile.

- Extracted output is written only through a descriptor-confined writer (`openat`, no symbolic-link following) beneath the chosen destination. Staging happens at most once, on the destination filesystem, after a free-space check. A changed archive is likewise written once, beside the archive, or in the working folder that Options sets (by default, for removable drives).
- Operations extract only what they need and avoid work that is quadratic in archive-controlled counts. The engine's folder walks keep a fixed number of files open, however deep the folders go, and the archives, files and folders it opens are close-on-exec, so a program started from 7zpfm inherits none of them (only upstream's brief read of `/dev/urandom`, which holds nothing private, is not).
- Restored or copied permissions are limited to `0777`, so no setuid, setgid or sticky bits.
- Untrusted text is displayed as plain text.
- Opening executable and script types asks first. Names with bidirectional controls, whitespace padding, control characters or bytes that are not UTF-8 are refused or flagged.
- On macOS, the source's quarantine attribute is carried to everything 7zpfm extracts, stages, exports or copies, so the system's own checks still apply.
- RAR support is read only.
- Release builds use compiler and linker hardening (below). CET (IBT and shadow stacks) protects only where the host operating system enforces it; elsewhere the markers have no effect.

These measures reduce risk but do not guarantee safety against hostile data. An archive can still exploit a bug that has not been found, in 7zpfm or in the 7-Zip engine. Take care with archives from untrusted sources.

## Hardening

Release builds are compiled and linked with standard protections against memory-corruption exploits:

- a stack protector and, on Linux, stack-clash protection, which stop the program when a stack frame is overwritten or the stack grows into other memory;
- `_FORTIFY_SOURCE`, which swaps common memory and string functions for bounds-checked versions;
- position-independent executables and a non-executable stack, plus, on Linux, relocation tables that become read-only at startup (full RELRO with BIND_NOW);
- on Linux x86-64, the CET markers for indirect-branch tracking (IBT) and shadow stacks (SHSTK). On a system that enforces them, they stop attacks that redirect indirect calls, jumps and returns.

These protections do not change how 7zpfm handles an archive; they make a bug in that handling harder to exploit, at little cost in speed. [Building 7zpfm](docs/build.md#hardening) lists the exact flags.

### The exception: upstream's LZMA assembly

Upstream 7-Zip's x86-64 builds for Linux and Windows use hand-written assembly for two hot routines: the LZMA decoder (`Asm/x86/LzmaDecOpt.asm`) and the match finder that multithreaded LZMA compression uses (`Asm/x86/LzFindOpt.asm`). Without them, 7zpfm decompressed LZMA about 40% slower than 7-Zip on the same machine; with them, the benchmark's decompression rating is level with 7-Zip's. So 7zpfm links both, built from the unchanged upstream files, as a deliberate exception to the hardening above:

- The compiler's protections do not apply to hand-written assembly.
- The assembler writes no CET markers, and one unmarked object removes IBT and SHSTK from the whole executable. Upstream's Linux builds link these objects as they are, so those builds carry no CET markers. 7zpfm's build marks the two objects itself. That is sound for these two routines: each is entered only by direct calls, makes no indirect jumps or calls, and returns with a single `ret`. They need no branch landing pads and do nothing a shadow stack rejects. An upstream release that changes either file must be checked against these conditions again.

Upstream's other x86-64 assembly (CRC, SHA, AES and sorting) stays in C. Those routines are reached through function pointers, so they would need landing pads, which means changing upstream's files. Their C versions already use the processor's AES and SHA instructions.

On Apple Silicon, the universal macOS app links upstream's ARM64 LZMA decoder (`Asm/arm64/LzmaDecOpt.S`) in its arm64 slice, as upstream's macOS ARM64 build does. Without it, decompression was about 20% slower. macOS has no CET markers to keep, but the caveat above about compiler protections applies.

The app's x86_64 slice for Intel-based Macs goes further than upstream, whose macOS Intel build uses the C code. It embeds the same x86-64 decoder and match finder code as Linux, from the same assembler, so the conditions above apply to it unchanged. On an Intel-based Mac, the benchmark showed about a 35% improvement with it.

## Use of AI

This app was built with extensive AI support, guided by a human being. Multiple
LLMs including Claude, Astra and local models were used on this project.
