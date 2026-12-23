# Building 7zpfm

The root CMake project builds one application per platform: the AppKit client on
macOS, and on Linux the Qt client (for KDE and other desktops) or the GTK 4
client. Each is a single executable with the 7-Zip engine linked in.

Run the commands from the source root. The tree can live anywhere, including a
folder whose name contains spaces; every input is resolved within it. CMake
writes absolute paths into its build folders, so configure a fresh build folder
after moving or copying the sources, and never carry a CMake cache over.

## Prerequisites

- Every build: CMake 3.16 or later, a C and C++17 compiler and Python 3.12 or
  later.
- Code for x86-64 (Linux on x86-64, and the x86_64 half of the macOS
  application): the MASM-syntax assembler `uasm`, or upstream's `asmc`; see
  [LZMA assembly and uasm](#lzma-assembly-and-uasm).
- macOS: Xcode, with its Swift 6 compiler.
- Qt client: Qt 6.2.4 or later with its Widgets and DBus development files. On
  Ubuntu 24.04: `build-essential cmake python3 pkg-config qt6-base-dev`.
- GTK client: GTK 4.14 or later with its development files, `pkg-config` and
  GLib's `glib-compile-resources`. On Ubuntu 24.04:
  `build-essential cmake python3 pkg-config libgtk-4-dev`.
- Regenerating the English translation template also needs Qt Linguist's
  `lupdate` on `PATH`, as `lupdate6` or `lupdate` (Ubuntu's `qt6-l10n-tools`
  installs it in `/usr/lib/qt6/bin`).

## build.sh

```sh
./build.sh [debug|release] [macos|qt|gtk]
```

The build type defaults to `release`, and the client to `macos` on macOS and
`qt` elsewhere. The script configures `build-<client>-<type>` and builds only the
application, with one job per processor. Run again, it rebuilds what changed.

| Client | Application |
|---|---|
| `macos` | `build-macos-<type>/swift/7zpfm.app`: universal (arm64 and x86_64) for release, the building Mac's own architecture for debug |
| `qt` | `build-qt-<type>/qt/7zpfm` |
| `gtk` | `build-gtk-<type>/gtk/7zpfm` |

## The CMake commands

`build.sh` runs the commands below. Run them yourself to pass other options.

### macOS

```sh
cmake -S . -B build-macos-release -DCMAKE_BUILD_TYPE=Release \
  '-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64' -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0
cmake --build build-macos-release --target zpf_swift_app -j 8
```

The application is `build-macos-release/swift/7zpfm.app`. Universal and 11.0
are also the defaults; a deployment target below 11.0 is refused. 11.0 is the
first macOS for arm64 and the oldest that Xcode's libc++ supports. Upstream's
macOS makefiles pin `-march=armv8-a` for arm64; 7zpfm keeps the compiler's
default for that target, the Apple M1, which every Apple Silicon Mac meets.
Swift modules and executable slices are built separately and combined with
`lipo`; the engine is linked into the one executable. Release Swift code is
compiled with `-O` in whole-module mode, Debug with `-Onone`.

With a deployment target below 12, the build copies Xcode's Swift concurrency
compatibility runtime into `Contents/Frameworks`, with its licence as
`Contents/Resources/notices/swift-LICENSE.txt`. On macOS 12 and later the
system's own Swift runtime takes precedence.

### Qt

```sh
cmake -S . -B build-qt-release -DCMAKE_BUILD_TYPE=Release -DZPF_LINUX_FRONTEND=qt
cmake --build build-qt-release --target zpf_fm_qt -j 8
```

The application is `build-qt-release/qt/7zpfm`. `ZPF_QT_MODE` chooses the
dependency mode: `auto` (the default) takes it from the Qt that CMake finds,
`pre-6.11` needs Qt 6.2.4 or later and earlier than 6.11, and `6.11+` needs Qt
6.11 or later. A mode that does not match the Qt found fails the configure.
[Linux Qt dependency modes](../port/packaging/linux-qt.md) has the details.

### GTK

```sh
cmake -S . -B build-gtk-release -DCMAKE_BUILD_TYPE=Release -DZPF_LINUX_FRONTEND=gtk
cmake --build build-gtk-release --target zpf_fm_gtk -j 8
```

The application is `build-gtk-release/gtk/7zpfm`. `ZPF_LINUX_FRONTEND` is `qt`
by default; give each client its own build folder.

### Installing a Linux client

```sh
cmake --install build-qt-release --prefix "$HOME/.local"
```

This installs `bin/7zpfm`, the desktop file
`share/applications/org.7zpfm.desktop` and the icon as
`share/icons/hicolor/<size>x<size>/apps/org.7zpfm.png` (16 to 1024 pixels) under
the prefix. Put `$HOME/.local/bin` on `PATH`. The GTK client installs the same
way from its build folder.

## LZMA assembly and uasm

On x86-64, the build assembles upstream's LZMA decoder and match finder
(`Asm/x86/LzmaDecOpt.asm` and `Asm/x86/LzFindOpt.asm`), as upstream's Linux
build does, for Linux and for the x86_64 slice of the macOS application.
Configuration fails without a MASM-syntax assembler: it looks for `uasm` or
`asmc` on `PATH`, or takes `-DZPF_MASM=<path>`. `-DZPF_X64_ASM=OFF` builds
upstream's C versions instead, as upstream's macOS Intel build does; they
decompress LZMA about 40% slower. On arm64 the build also assembles upstream's
ARM64 LZMA decoder with the compiler's own assembler (`ZPF_ARM64_LZMA_ASM`, on
by default). The README's
[exception to the hardening](../README.md#the-exception-upstreams-lzma-assembly)
explains why the assembly is used.

Arch and CachyOS package `uasm`; Debian, Ubuntu and Homebrew do not, so build it
from [UASM](https://github.com/Terraspace/UASM), in a folder outside this source
tree:

```sh
git clone --depth 1 --branch v2.57r https://github.com/Terraspace/UASM
cd UASM
```

On Linux:

```sh
make -f Makefile-Linux-GCC-64.mak
```

On macOS, it builds with current Xcode clang in GNU C89 mode:

```sh
flags='-DNDEBUG -O2 -std=gnu89 -funsigned-char -Wno-error=implicit-function-declaration'
flags="$flags -Wno-error=int-conversion -Wno-error=incompatible-function-pointer-types"
make -f Makefile-OSX-Clang-64.mak CC=clang "extra_c_flags=$flags"
```

Either way, then put the folder `GccUnixR`, which holds `uasm`, on `PATH`, or pass
`-DZPF_MASM=<path>` with the path of `uasm` itself.

## Hardening

`ZPF_HARDENING` (on by default) applies `port/build/hardening.cmake` to the
engine and the Qt and GTK clients: `-fstack-protector-strong`,
`-Wformat -Wformat-security` and, outside Debug builds, `_FORTIFY_SOURCE` (level 3
with glibc 2.34 or later, otherwise 2). On Linux it adds
`-fstack-clash-protection`, `-fcf-protection=full` on x86-64 and
`-Wl,-z,relro,-z,now,-z,noexecstack`. Each flag is used only when the toolchain
accepts it.

The LZMA assembly is the one exception (see the README). `port/build/asm_code.py`
checks each assembled x86-64 object (one code section, no relocations, the
routine at its start) and extracts its code. On Linux the assembler writes no
CET or stack notes, so the build marks each object with a relocatable link
(`-z ibt -z shstk -z noexecstack`). On macOS, `port/build/x64_slice_code.S.in`
embeds the extracted code in the x86_64 slice,
`port/core/upstream/LzmaDecOpt_arm64.S` assembles the ARM64 decoder in the arm64
slice, and each is empty in the other slice. `-Xarch_<arch>` definitions build
`LzmaDec.c` for the external decoder in each slice and rename the x86_64 slice's
C match finder.

## Debug builds

Debug builds compile all C and C++ without optimization, upstream's code
included, where every other build uses `-O2`. They also keep assertions in port
code (upstream objects always build with `NDEBUG`) and turn on
`ZPF_CONTEXT_GUARD`, which stops the process when two threads use one engine
context at once. `-DZPF_CONTEXT_GUARD=ON` adds it to any build.

## Tests

Building never runs the tests, and nothing here needs them. To run the optional
suite, which builds its own test program in `build-tests/`:

```sh
tests/run
```

[Tests](../tests/README.md) says what it checks and how to read its output.

## Translation catalogues

Each client's build copies the catalogues in `port/i18n/` into the application
(`catalogue.py native-copy`): the Qt and GTK clients compile them into the
executable, and the macOS application keeps them in its `Resources`. The build
refuses stale catalogues: it stops when `merged_en.ts` is not the merge of
`7zpfm_en.ts` and `native_en.ts`, or when `catalogue-manifest.json` does not
match the catalogues. After changing user-visible text in the source, or a
catalogue, regenerate them in this order:

```sh
python3 port/i18n/extract.py          # 7zpfm_en.ts and 7zpfm_en.po; needs lupdate
python3 port/i18n/extract_native.py   # native_en.ts, from the Swift client
python3 port/i18n/catalogue.py merge     # merged_en.ts
python3 port/i18n/catalogue.py manifest  # catalogue-manifest.json
```

Each takes `--check` to report a stale output without writing it. To bring a
translation up to a changed template, run
`python3 port/i18n/catalogue.py update port/i18n/7zpfm_<locale>.ts --language <locale> --output <file>`;
`catalogue.py quality <catalogue>` reviews one.
[Translations](../port/i18n/README.md) describes the catalogues.

## Formatting

Port C/C++ follows `port/.clang-format` (clang-format 23) and Swift follows
`port/backends/swift/.swift-format` (the `swift format` of the Xcode toolchain):
one statement per line, 110 columns, with string literals and comments left as
written. `port/abi/` and `port/specs/` are not reformatted: the ABI headers and
the shared About/command tables are line-oriented and read line by line by tools.
`vendor/7zip/` is never formatted.

```sh
find port \( -name '*.c' -o -name '*.cpp' -o -name '*.h' -o -name '*.hpp' \) -print0 \
  | xargs -0 clang-format -i --style=file
swift format format -i -r port/backends/swift
```

## Upgrading 7-Zip

`vendor/7zip/` is an exact upstream source drop and is never edited. To move to
a new upstream release:

1. Replace `vendor/7zip/` with the release tag's files exactly as Git stores
   them (`git cat-file blob`, or a checkout with `vendor/7zip/** -text` in
   `.git/info/attributes`). The release archive and `git archive` write CRLF
   line ends into the `.dsp` and `.dsw` files, so their bytes differ. Record the
   `repository`, `version`, `tag`, `commit` and `release_date` in
   `UPSTREAM.json`, and regenerate `UPSTREAM.sha256` (one
   `<SHA-256>  vendor/7zip/<path>` line per file, sorted by path).
2. Regenerate the source list with
   `python3 port/build/gen_core_sources.py > port/build/core_sources.cmake` and
   review new or removed upstream objects.
3. Review every adapted upstream file against the upstream diff between the two
   releases:
   - Patched files: `python3 port/build/vendor_patch.py check .` names each
     patch whose upstream file changed. Apply the patch's changes to a copy of
     the new upstream file, guided by its hunk reasons, then run
     `python3 port/build/vendor_patch.py refresh . port/patches/<path>.patch <copy>`.
     Refresh pins the new base and keeps the reasons by position; check them.
   - Shims and per-source definitions: `zpf_winshim.h`, `win_resources_zpfm.cpp`,
     `register_arc_zpfm.cpp`, `Alloc_zpfm.c` and `Threads_zpfm.cpp` must still
     match the upstream declarations they stand in for.
   - Port-owned rewrites: compare `WorkDir_zpfm.cpp`, `ZipRegistry_zpfm.cpp` and
     `PanelSort_zpfm.cpp` with the upstream changes to the files they replace.
     `WorkDir_zpfm.cpp` also relies on `CTempFile::MoveTo` (`Windows/FileDir.cpp`)
     stopping the removal of its file before it renames, which is how a
     committed temporary is forgotten.
   - Copy out names a file a failed write left partial, and stages a twin
     again, by the path upstream's extraction writes the item at, made from
     the item's names as the extraction takes them (a tree-structured
     archive's from its folders' names), not from the handler's item path,
     which may write a name otherwise (NTFS gives a '\\' as '_'). Recheck
     that `CArc::GetItem` still takes a tree-structured item's parts from its
     parents and that `Correct_FsPath` still changes only '/' on Linux and
     macOS. A xar archive reports a failed write as a data error, which keeps
     the item.
   - Changed files without a patch: read their diff for new calls into port
     code (the open, extract and update callbacks, streams, progress, and the
     properties the port answers, such as the archive's name).
   - x86-64 assembly: when `Asm/x86/LzmaDecOpt.asm`, `LzFindOpt.asm` or
     `7zAsm.asm` changes, confirm that both routines are still entered only by
     direct calls, make no indirect jumps or calls and return with one `ret`.
     The build's CET marking relies on that.
   - [Upstream fixes](upstream-fixes.md): where upstream has fixed a recorded
     defect, remove the port correction and move the entry to "Resolved
     upstream". Re-pin the remaining entries.
   - Commands: regenerate the command table (`port/specs/commands.inc`) from
     upstream's menu resource with `python3 port/build/gen_commands.py`, and
     review the upstream menu and context-menu commands that were added or
     removed. Implement each new feature in the core and every client, or
     declare it absent with its reason in `DIVERGENCES.md` or
     `docs/limitations.md`. Panel keys and dialog controls are not in that
     table: read the upstream diff of `UI/FileManager/PanelKey.cpp` and the
     dialog `.rc` files for those, and follow or declare each change the same
     way.
4. Update the engine version and release date where the tree states them.
   The build and the Swift bundle read the version from
   `vendor/7zip/C/7zVersion.h`. These state it as text: `README.md`,
   `LICENSE.md`, `DIVERGENCES.md`, `docs/packaging.md`, `docs/limitations.md`,
   `docs/upstream-fixes.md` ("Reviewed release"),
   `port/packaging/BINARY-README.md`, `port/abi/zpfm.h` and
   `port/core/upstream/PanelSort_zpfm.cpp`. Search for the old version, also as
   a regular expression, and the old date, for example
   `grep -rnF -e 26.04 -e '26\.04' -e 2026-10-05 --exclude-dir=vendor .`;
   leave mentions that record where a reference came from.
5. Regenerate the translation catalogues
   ([Translation catalogues](#translation-catalogues)): upstream's resource
   strings feed the English template.

`python3 port/build/vendor_patch.py check .` applies every patch to its pinned
upstream file and rejects stale pins, missing hunk reasons, non-canonical
patches and patches that the source list does not use. When a modified upstream
tree is supplied with `-DZPF_VENDOR=<path>`, the build applies the patches to it;
a changed upstream file that has a patch must be refreshed the same way.
