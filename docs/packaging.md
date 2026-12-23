# Packaging

This describes how to make the downloads from release builds: the macOS
application as a zip and a drag-install disk image, signed and notarized with
your own Developer ID; the Linux Qt and GTK archives; and a source tarball.
Nothing here uploads or publishes anything.

## Licence, notices and version

7zpfm includes 7-Zip 26.06, Copyright (C) 1999–2026 Igor Pavlov. The portable
additions are licensed under LGPL-2.1-or-later. There is no warranty. RAR
support is reading only; the unRAR code may not be used to develop a RAR
(WinRAR) compatible archiver or recreate its proprietary compression algorithm.

Every binary package carries the notices from `vendor/7zip/DOC/`:
`License.txt`, `copying.txt` (the LGPL 2.1) and `unRarLicense.txt`. Each client
also embeds them at build time and shows them in About.
`port/packaging/notices/swift-LICENSE.txt` is the licence of the Swift runtime
the macOS build bundles. `port/packaging/BINARY-README.md` is the README of the
Linux archives. Binary packages hold no source; the GitHub release page names
the source revision each download was built from.

7zpfm's own version is `productVersion` in `port/specs/about_spec.h`: About
shows it, and `--version` prints it with the engine's version and the number of
archive formats. A release changes the version in that one line and adds its
entry to `CHANGELOG.md`.

## macOS

7zpfm is distributed directly, not through the Mac App Store.

### The application

```sh
./build.sh release macos
app=build-macos-release/swift/7zpfm.app
mkdir -p "$app/Contents/Resources/notices"
cp vendor/7zip/DOC/License.txt vendor/7zip/DOC/copying.txt \
  vendor/7zip/DOC/unRarLicense.txt "$app/Contents/Resources/notices/"
```

The application is universal (arm64 and x86_64) with a minimum of macOS 11.0,
one executable with the engine linked in, its icon, translation catalogues and,
for systems before macOS 12, Xcode's Swift concurrency runtime in
`Contents/Frameworks` with its licence in `Contents/Resources/notices`. System
frameworks and the system's Swift libraries come from macOS.

### Signing and notarizing

Sign with your Developer ID Application certificate, with the hardened runtime
and a timestamp, nested code first. Store your notarization credentials once
with `xcrun notarytool store-credentials <profile>`. Then:

```sh
identity='Developer ID Application: <your name> (<team ID>)'
codesign --force --timestamp --options runtime --sign "$identity" "$app"/Contents/Frameworks/*.dylib
codesign --force --timestamp --options runtime --sign "$identity" "$app"
ditto -c -k --norsrc --noextattr --keepParent "$app" 7zpfm-macos.zip
xcrun notarytool submit 7zpfm-macos.zip --keychain-profile <profile> --wait
xcrun stapler staple "$app"
rm 7zpfm-macos.zip
ditto -c -k --norsrc --noextattr --keepParent "$app" 7zpfm-macos.zip
```

The zip is made again after stapling so that it holds the stapled ticket.
`--norsrc` and `--noextattr` keep `ditto` from adding `._` sidecar files inside
the application, which can break its signature when another tool unpacks it.
Sign after copying the notices in: any later change to the bundle breaks its
signature. Apple's [notarization
documentation](https://developer.apple.com/documentation/security/notarizing-macos-software-before-distribution)
covers the details.

### Disk image

```sh
python3 port/packaging/macos_dmg.py --app "$app" --output 7zpfm.dmg
```

`port/packaging/macos_dmg.py` wraps an existing, already signed `7zpfm.app` in
a drag-install disk image. It needs a macOS whose `diskutil` has the `image`
verb, Xcode, and a logged-in desktop: it lays out the window through Finder
automation, which macOS may ask you to allow. The output must not exist yet. It
copies the app without changing its files, adds an Applications shortcut and a
background (drawn by `port/packaging/dmg_background.swift`) that says to drag
the app to Applications and to eject the disk after copying, saves the Finder
window layout, and writes a compressed read-only image, which it verifies with
`hdiutil verify`. It refuses an image that holds anything else or whose app
differs from the one given, and prints the image's path and SHA-256.
`port/packaging/macos_disk.py` holds its check of the blank image's disk before
that disk is erased. There is no installer, no automatic copy and no
application launch, and the tool neither signs nor uploads.

Sign, notarize and staple the image itself:

```sh
codesign --force --timestamp --sign "$identity" 7zpfm.dmg
xcrun notarytool submit 7zpfm.dmg --keychain-profile <profile> --wait
xcrun stapler staple 7zpfm.dmg
shasum -a 256 7zpfm-macos.zip 7zpfm.dmg > SHA256SUMS
```

Stapling changes the files, so write the checksums last.

## Linux

A Linux build needs at least the glibc, C++ runtime and Qt or GTK it was built
against, so the downloads are built on Ubuntu 24.04, the oldest system any of
them is for. The downloads are:

| Archive | Built with |
|---|---|
| `7zpfm-linux-x86_64-qt-6.11-plus.tar.gz` | Qt 6.11 or later (`ZPF_QT_MODE=6.11+`) |
| `7zpfm-linux-x86_64-qt-pre-6.11.tar.gz` | Qt 6.2.4 (`ZPF_QT_MODE=pre-6.11`) |
| `7zpfm-linux-x86_64-gtk-4.14-plus.tar.gz` | GTK 4.14, as on Ubuntu 24.04 |

The published downloads are compiled with `-march=x86-64 -mtune=generic` (in
`CMAKE_C_FLAGS` and `CMAKE_CXX_FLAGS`), so they need only the baseline x86-64
instruction set. That also needs Ubuntu 24.04: a newer or tuned distribution's
own startup files can mark every program linked there as needing a newer
processor, whatever the flags, and the system then refuses to start it on an
older one. In each archive, `readelf -n 7zpfm/bin/7zpfm` must show the line
`x86 ISA needed: x86-64-baseline`. [Linux Qt dependency
modes](../port/packaging/linux-qt.md) gives the Qt modes and the systems each
download runs on.

Install the build into a staging folder named `7zpfm`, add the notices and the
README, and pack it:

```sh
./build.sh release qt
stage=$(mktemp -d)
cmake --install build-qt-release --prefix "$stage/7zpfm"
mkdir "$stage/7zpfm/notices"
cp vendor/7zip/DOC/License.txt vendor/7zip/DOC/copying.txt \
  vendor/7zip/DOC/unRarLicense.txt "$stage/7zpfm/notices/"
cp port/packaging/BINARY-README.md "$stage/7zpfm/README.md"
tar -C "$stage" --numeric-owner -czf 7zpfm-linux-x86_64-qt-6.11-plus.tar.gz 7zpfm
sha256sum 7zpfm-linux-*.tar.gz > SHA256SUMS
```

The GTK archive is made the same way from `build-gtk-release`. The archive holds
`7zpfm/bin/7zpfm`, with its translations compiled in;
`7zpfm/share/applications/org.7zpfm.desktop`; the icon as
`7zpfm/share/icons/hicolor/<size>x<size>/apps/org.7zpfm.png` in sizes from 16
to 1024 pixels; `7zpfm/notices/`; and `7zpfm/README.md`. It needs no installer:
run `7zpfm/bin/7zpfm`, or copy `bin` and `share` into an installation prefix.
Options > System registration installs the icons into the user's hicolor
folders and writes a launcher for the running executable. Qt or GTK, their
plugins and the other system libraries come from the distribution.

Each build also writes its catalogues' identity manifest, as
`translations/catalogue-manifest.json` in the client's folder of the build
(`qt/`, `gtk/` or `swift/`); `python3 port/i18n/catalogue.py compare <before> <after>`
compares two builds'.

## Source tarball

From the folder that holds this tree (here named `7zpfm`):

```sh
COPYFILE_DISABLE=1 tar --no-xattrs --numeric-owner -czf 7zpfm-<version>-source.tar.gz \
  --exclude=.git --exclude='build-*' --exclude=dist --exclude=__pycache__ \
  --exclude=.DS_Store 7zpfm
```

`COPYFILE_DISABLE=1` and `--no-xattrs` keep a Mac's `tar` from adding a `._`
sidecar file and Apple's attributes for each file, and `--numeric-owner` leaves
your account name out.

`tar` keeps upstream's files byte for byte, as `UPSTREAM.sha256` records them.
`git archive` and GitHub's generated source downloads write CRLF line ends into
upstream's `.dsp` and `.dsw` files (`vendor/7zip/.gitattributes`); the build does
not use those files.

The tree holds everything needed to rebuild 7zpfm as [Building
7zpfm](build.md) describes. No signing key, activation or publisher service is
needed to rebuild, relink or run a modified application. To build against a
modified copy of upstream, pass `-DZPF_VENDOR=/absolute/path` to the configure.

## Checking the packages

Before writing the final checksums, run this on every download:

```sh
python3 port/packaging/check_packages.py 7zpfm*.tar.gz 7zpfm-macos.zip 7zpfm.dmg
```

It opens each package and fails if one holds `._` sidecar files, `__MACOSX` or
`.DS_Store` entries, Apple's attributes or files owned by your account's name.
A disk image can be checked only on macOS.
