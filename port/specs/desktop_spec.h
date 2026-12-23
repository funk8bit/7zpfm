// The archive types 7zpfm registers with the desktop and the actions a file
// manager can ask for, for every platform: the core reads them (the desktop
// selection, the Linux registration), and desktop_bundle.py reads this file
// line by line for the macOS bundle. No engine or toolkit types.
#pragma once
namespace zpf_desktop {
// Upstream's System page rows: the extensions of 7z.dll's list in its order
// (Bundles/Format7zF/resource.rc, string 100). mime is the freedesktop type
// (application/x-7zpfm-* where the shared MIME database has none: 7zpfm
// declares it while it is that type's default), aliases the other types the
// database has given such files ("a;b;"), uti the macOS type identifier
// (org.7zpfm.* where macOS declares none: the bundle imports it), disk 1 for
// a disk image, 0 for an archive.
struct Archive {
  const char *extension;
  const char *mime;
  const char *aliases;
  const char *uti;
  int disk;
};
inline constexpr Archive archives[] = {
  {"7z", "application/x-7z-compressed", "", "org.7-zip.7-zip-archive", 0},
  {"zip", "application/zip", "application/x-zip-compressed;", "public.zip-archive", 0},
  {"rar", "application/vnd.rar", "application/x-rar;application/x-rar-compressed;", "com.rarlab.rar-archive", 0},
  {"001", "application/x-7zpfm-001", "", "org.7zpfm.001", 0},
  {"cab", "application/vnd.ms-cab-compressed", "", "com.microsoft.cab", 0},
  {"iso", "application/vnd.efi.iso", "application/x-cd-image;application/x-iso9660-image;", "public.iso-image", 1},
  {"xz", "application/x-xz", "", "org.tukaani.xz-archive", 0},
  {"txz", "application/x-xz-compressed-tar", "", "org.tukaani.tar-xz-archive", 0},
  {"lzma", "application/x-lzma", "", "org.7zpfm.lzma", 0},
  {"tar", "application/x-tar", "", "public.tar-archive", 0},
  {"cpio", "application/x-cpio", "", "public.cpio-archive", 0},
  {"bz2", "application/x-bzip2", "application/x-bzip;", "public.bzip2-archive", 0},
  {"bzip2", "application/x-7zpfm-bzip2", "", "org.7zpfm.bzip2", 0},
  {"tbz2", "application/x-bzip2-compressed-tar", "application/x-bzip-compressed-tar;", "public.tar-bzip2-archive", 0},
  {"tbz", "application/x-bzip2-compressed-tar", "application/x-bzip-compressed-tar;application/x-bzip1-compressed-tar;", "public.tar-bzip2-archive", 0},
  {"gz", "application/gzip", "application/x-gzip;", "org.gnu.gnu-zip-archive", 0},
  {"gzip", "application/x-7zpfm-gzip", "", "org.gnu.gnu-zip-archive", 0},
  {"tgz", "application/x-compressed-tar", "", "org.gnu.gnu-zip-tar-archive", 0},
  {"tpz", "application/x-7zpfm-tpz", "", "org.7zpfm.tpz", 0},
  {"zst", "application/zstd", "", "org.7zpfm.zst", 0},
  {"tzst", "application/x-zstd-compressed-tar", "", "org.7zpfm.tzst", 0},
  {"z", "application/x-compress", "", "public.z-archive", 0},
  {"taz", "application/x-tarz", "", "org.7zpfm.taz", 0},
  {"lzh", "application/x-lha", "application/x-lzh-compressed;", "org.7zpfm.lha", 0},
  {"lha", "application/x-lha", "application/x-lzh-compressed;", "org.7zpfm.lha", 0},
  {"rpm", "application/x-rpm", "", "org.7zpfm.rpm", 0},
  {"deb", "application/vnd.debian.binary-package", "application/x-deb;", "org.7zpfm.deb", 0},
  {"arj", "application/x-arj", "", "org.7zpfm.arj", 0},
  {"vhd", "application/x-vhd-disk", "application/x-virtualbox-vhd;", "org.7zpfm.vhd", 1},
  {"vhdx", "application/x-vhdx-disk", "application/x-virtualbox-vhdx;", "org.7zpfm.vhdx", 1},
  {"wim", "application/x-ms-wim", "", "org.7zpfm.wim", 1},
  {"swm", "application/x-ms-wim", "", "org.7zpfm.wim", 1},
  {"esd", "application/x-7zpfm-esd", "", "org.7zpfm.esd", 1},
  {"fat", "application/x-7zpfm-fat", "", "org.7zpfm.fat", 1},
  {"ntfs", "application/x-7zpfm-ntfs", "", "org.7zpfm.ntfs", 1},
  {"dmg", "application/x-apple-diskimage", "", "com.apple.disk-image-udif", 1},
  {"hfs", "application/x-7zpfm-hfs", "", "org.7zpfm.hfs", 1},
  {"xar", "application/x-xar", "", "com.apple.xar-archive", 0},
  {"squashfs", "application/vnd.squashfs", "", "org.7zpfm.squashfs", 1},
  {"apfs", "application/x-7zpfm-apfs", "", "org.7zpfm.apfs", 1},
};
// The file manager's actions (Dolphin's service menus, Finder Services), in
// the 7-Zip submenu's order, each with its row of the 7-Zip page
// (upstream's ContextMenuFlags.h bit).
struct Action {
  const char *name;
  unsigned flag;
};
inline constexpr Action actions[] = {{"open", 0x20},      {"extract", 0x1},     {"here", 0x2},
                                     {"extract_to", 0x4}, {"test", 0x10},       {"add", 0x100},
                                     {"quick_7z", 0x200}, {"quick_zip", 0x1000}};
}
