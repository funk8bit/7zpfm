# Current capabilities and limitations

Linux/Qt and macOS/Swift use the same 7-Zip 26.06 engine. Windows is served by
upstream 7zFM. General organization and workflow behavior are preserved within
each native toolkit; native visual styling is not a Windows pixel copy.

- RAR is read-only. Self-extracting archive creation remains deferred. Handler
  capabilities determine available compression and metadata options.
- Alternate-stream browsing and network discovery are not implemented. The
  Alternate streams command stays disabled and there is no network browser;
  macOS also lists both as unavailable under Help > macOS Capabilities. Virtual Volumes and
  ordinary mounted filesystem paths remain available. macOS resource-fork/xattr
  browsing and Bonjour discovery are not implemented as substitutes. As in
  7zFM, the streams of items in disk images and WIM are not listed in their
  folders (7zFM shows them through Alternate streams only); Test and hashing
  of an item count them, with 7zFM's rows.
- Windows shell extensions, system menus, registry-wide associations and OLE do
  not map directly. Linux uses user MIME/Dolphin integration; macOS uses Launch
  Services, Services and Dock integration. On Linux the taskbar shows an
  operation's progress but not upstream's paused and error states: the
  launcher protocol KDE Plasma reads (Unity LauncherEntry) has neither; the
  progress window shows both, and the macOS Dock shows them. macOS large-page allocation is
  dropped. Windows security descriptors and alternate streams are neither
  stored when adding to an archive nor restored when extracting. A stream an
  archive lists as an item (RAR) is left out of a copy and named, not
  supported, and Extract leaves streams out without a word. Link makes
  hard and symbolic links; Windows directory junctions and WSL links have no
  counterpart. Its one Symbolic Link choice serves files and folders alike,
  since a symbolic link on Linux and macOS has no file or folder kind; 7zFM
  offers one for files and one for folders. Add to Archive's "Compress shared files" has nothing to
  change: Linux and macOS always let 7zpfm read files that other programs
  have open for writing. Linux shows the option checked and disabled; macOS
  leaves it out. On macOS, Add to Archive's Browse ("...") asks before it
  names a file that exists, as every macOS save panel asks; 7zFM's does not.
  On Linux it asks nothing, as 7zFM, unless the desktop's own file dialog is
  used through a portal that always asks. The Options dialog's "Do not change
  source files last access time" is shown disabled on macOS: macOS has no
  option to read a file without updating its last access time, as Linux's
  O_NOATIME does (a volume mounted noatime never updates it).
  7-Zip's own Linux and macOS code takes the option and ignores it.
- Tree-structured archives (WIM and disk images, whose items name their
  parents) are listed as upstream lists them, by their own names at any depth;
  WIM and NTFS give an item deeper than 4,096 levels, or whose path is 32,768
  characters or longer, the path `[LONG_PATH]/[LONG_PATH_ITEM]` (its Path in
  Properties), and such a WIM is not changed (DIVERGENCES.md). Other archives are listed by item path, as
  upstream lists them: a path of 32,768 or more characters is listed as
  `[LONG_PATH_FILE_n]` or `[LONG_PATH_DIR_n]`, and the archive is read-only; a
  folder deeper than 1,024 levels is `[LONG_PATH]`, and a copy out of such a
  folder is refused, as upstream refuses it ("The operation cannot be called
  from a folder that has a long path."). A 7z name of
  16,383 or more UTF-16 units is listed under the archive's own name. Such an
  item keeps its real name inside the archive: Extract and Copy fail for it
  ("File name too long"; no system takes a name over 255 bytes), and Test and
  hashing read it. A copy out of an archive whose items' paths in it are
  longer than the system takes whole (1,024 bytes on macOS, 4,096 on Linux)
  is made below the selected items' folder, as 7zFM copies.
- Paths longer than the system takes as one path (1,024 bytes on macOS, 4,096
  on Linux) are reached, as 7zFM reaches them on Windows: such a folder is
  shown, copied, moved, extracted, added, tested and hashed whole, up to 1,024
  names in its path (upstream's listing names a folder deeper than 1,024 levels
  `[LONG_PATH]`); what lies deeper, and a single name longer than 255 bytes,
  is refused ("File name too long") and the operation goes on. Other programs
  may not open a path that long: a file on disk is handed to them by its own
  path, and an archive's items as copies under a short one. macOS's own file
  calls take no longer path: there Auto Refresh cannot watch such a folder
  (the status line says so, and Refresh lists it again), Move to Trash of an
  item in it fails "File name too long" (Shift+Delete deletes it
  permanently), and a drag of an archive's items into a folder that deep in
  another program fails.
- Archive text that reaches the window is at most 128 KiB. A longer property
  value, open error, message or report line (a link target, an item's path in
  an extraction error or in Test's summary) is cut there and ends with " ...";
  an item path longer than that is refused as "file name too long". The names
  upstream lists never reach it (see above). Checksum files keep full names,
  and a comment longer than 65,535 bytes is refused, not cut, since it is
  written back.
- Upstream propagates the Windows Zone.Identifier stream. On macOS, 7zpfm
  propagates the equivalent `com.apple.quarantine` attribute instead. Every file
  and directory extracted from a quarantined archive receives the archive's
  value, without the archive's Gatekeeper approval bits. This includes copies
  staged for Open/View/Edit/Diff, drag/clipboard/file-promise exports and
  nested-archive caches. Filesystem copy, move, Split and Combine keep each
  source's own value. Archive updates keep the archive's value. A mail
  attachment takes the value of its first quarantined input. Symbolic links
  themselves are not marked. A destination filesystem that cannot store
  extended attributes receives no attribute. A source whose value cannot be
  read (or one over 4 KiB, far longer than any real value) is not copied or
  extracted: the item fails, naming the source and the reason. As a backstop,
  the app declares
  `LSFileQuarantineEnabled`: when started through Launch Services, the system
  quarantines every file it creates, including new archives and copies of
  unquarantined files. Linux has no equivalent mechanism.
- Extraction confines absolute stored paths under the selected destination,
  except with Absolute pathnames, which writes them to their original locations
  with the user's own permissions ([DIVERGENCES.md](../DIVERGENCES.md)). Symbolic/hard links
  require validated destinations; special files refuse. Parser/read-only/stale
  archive contexts and unaddressable mutations refuse visibly.
- 7zpfm trusts the machine it runs on: the system, its kernel and the user's
  account. Archive contents are untrusted, and their names, links, sizes and
  data are checked before anything is written. 7zpfm does not defend against
  another program changing the folders it works in while an operation runs
  (a folder replaced by a link between a check and the write, deletion,
  permission or time change that follows it), nor against other programs of
  the same user asking it, through macOS Services or KDE's drag-extract
  service, to extract or compress.
- A volume set (split or multi-volume archive) and an archive with data after
  its end are not updated or changed, as in upstream.
- What can be changed in an archive follows its handler, as in upstream.
  Single-stream archives (gzip, bzip2, xz, zstd) hold one item named after the
  archive: it can be edited and written back, and a gzip item renamed, but
  items cannot be added, deleted or made. An archive reached through a linked
  folder is changed in the file the link leads to; an archive that is itself a
  symbolic link is not replaced.
- Archive member Trash is unavailable because members are not standalone
  recoverable filesystem objects. Filesystem Trash is recoverable; confirmed
  permanent deletion is separate. Failed staged operations preserve uncommitted
  originals but may leave completed copies or recovery files.
- A copy of an archive member handed to another program is kept as a recovery
  copy when you choose Keep Recovery, or when it cannot be read back or written
  back; a copy no program received (a declined open, a program that does not
  start) is removed. Archive Diff does not write back. Close the programs using
  kept exports, mail attachments or recovery copies before Delete Temporary
  Files removes them.
- Linux deferred archive drag export depends on KDE receiver support; compatibility
  mode uses temporary exports.
- On Linux, Compress and email hands its archive to the mail program through
  xdg-email, whose way to Thunderbird splits an attachment's path at a comma
  and changes a backslash. The archive's own name takes '_' for them
  (DIVERGENCES.md), but the folder 7zpfm keeps its temporary files in (below
  `$XDG_CACHE_HOME`) is used as it is: with a comma or a backslash in that
  folder's path, Thunderbird is given a file that does not exist.
- Extraction dictionary limits cover the supported RAR dictionary requests, not
  total process memory. Compression memory figures are the Add dialog's
  estimates, as 7zFM's: OK refuses settings whose estimate is over the limit
  chosen, and the compression then picks its threads under that limit; neither
  caps the process's memory.
  Background scheduling affects registered workers and reports failures; it does
  not claim I/O-priority control.
- Inputs that cannot be read are handled as in upstream's file manager, and
  each is listed with its reason. Archive creation and copies into an archive
  leave out what they cannot list, examine or open, and archive creation a
  selected item that has gone. A filesystem copy creates a folder it
  cannot list empty and goes on, but stops at a file it cannot open. Hashing
  leaves out what it cannot find, open or read, including a damaged member of an
  archive, and counts each in "Errors"; checksum files do the same but stop at
  a read failure, as upstream's do. A permanent delete removes everything it
  can inside a selected folder, keeps what it cannot remove and gives the
  reason; across the selection it stops at the first item that fails, as
  upstream's does. Move to Trash asks about an item it cannot move (Try Again,
  Skip or Cancel) and never deletes it permanently instead. Where moves differ
  from upstream, see [DIVERGENCES.md](../DIVERGENCES.md).
- Extraction goes on past items that fail, as upstream does: each is listed
  with its reason, the rest is extracted, and a stop (cancel, a full disk)
  keeps what was extracted before it. Several archives extract as one
  operation: one that cannot be opened is listed and the next is extracted.
- A '*' in the folder an archive on disk is extracted into stands for that
  archive's name, as upstream reads it, wherever it is in the path, so a folder
  whose name holds '*' cannot be extracted into: Extract, Extract Here and
  Extract to all replace it.
- Archive member names are extracted as upstream extracts them on Linux and
  macOS: ':' and '\\' are kept, and "." and ".." parts are dropped wherever
  they are, so a member "../x.txt" is extracted as x.txt beneath the
  destination and a file named ".." as "_". Copied or moved into another
  archive, or within its own, what a folder named "." or ".." holds is
  stored as extraction writes it. An archive's folder named ".."
  is listed and opened as any other folder; a path typed or kept with it
  (Folders History, a bookmark) takes ".." as the folder above when it is
  opened from outside the archive, as 7zFM does, and opens the folder while
  the archive is open. Two members with one name are
  both extracted, tested and hashed, the second meeting the replace question
  when it is written. Renaming, commenting, deleting, moving, opening inside,
  viewing, editing, opening outside or comparing (Diff) one of two members
  with the same name is refused, because operations name members rather than
  list rows. In a disk image or
  WIM (archives whose items name their parent folders), two folders of one
  path are both listed, but opening either shows the first, as a typed path
  does in 7zFM; the second's items are shown, copied and opened from Flat
  View and Tree view, which list each folder's own items.
- Add stores a file's name as it is, as upstream does on Linux and macOS: a
  '\\' is part of the name. 7zpfm and 7-Zip read such a member back by that
  name; a tool that follows Windows rules may read the '\\' as a folder
  separator.
- A Linux file name is bytes. A byte of one that is not UTF-8 is shown as
  7-Zip's escape character for it (U+EF80 to U+EFFF, which fonts draw as a
  box), as 7zFM shows a member of an archive whose name is not UTF-8, and the
  name acts on the file it names: listing, Rename, Delete and the Trash, Copy,
  Move, Add, Extract, the path box, the history, the clipboard, drags and Auto
  Refresh. Such a file is not handed to another program to open, view or
  edit, as a name with hidden characters is not, because it cannot be shown
  as it is; nor is a name holding one of U+EF80 to U+EFFF itself, which 7zpfm
  cannot tell from an escape. Comment refuses such a name, since descript.ion
  is UTF-8, and a mailed archive's name takes '_' for such a byte. Qt's file
  dialogs ("...") cannot show a folder below one whose name is not UTF-8: the
  dialog starts at the folder above it, where such a folder is listed with
  U+FFFD and choosing it names another folder; such a path is typed instead.
  7zpfm kept in a folder whose path is not UTF-8 does not register itself with
  the desktop (desktop files hold UTF-8): it says so. KDE's drag-and-extract
  protocol carries text: such a folder is not a destination for it. A link's
  target is kept as its bytes when the link is copied, moved or added to an
  archive.
- macOS file systems (APFS, HFS+) refuse names that are not UTF-8; on one that
  holds them (NFS, a FUSE mount) such a name is shown with its escape
  characters and cannot be opened, as in 7-Zip's macOS build, and a member of
  an archive whose name is not UTF-8 is extracted under its escape characters.
- A member whose name holds half of a UTF-16 surrogate pair (an archive made
  on Windows from a damaged name) is listed with U+FFFD in its place, as in
  7-Zip's macOS build, and acted on as stored: it opens, and is tested,
  copied, extracted, renamed and deleted. A copy writes the half as 7-Zip
  does: U+FFFD on macOS, its three bytes (a name that is not UTF-8) on Linux,
  where such a member is therefore not handed to another program to open,
  view or edit. Where 7zFM keeps the half, 7zpfm gives U+FFFD: in the path
  box and Folders History, so a typed path or a pick from the history opens
  the folder above such a folder; in a Rename that changes the name (one
  confirmed as proposed changes nothing); and in a copy into another archive,
  which is made from files written as above.
- Add to Archive's Parameters text is held to 4096 bytes, because it is saved
  with the settings and read back; every word within it is handed to the
  compression as upstream hands it.
- Test, including Test of checksum files, goes on past items and archives that
  fail and lists each, as upstream does; its summary, ending "There are no
  errors", appears only when nothing failed.
- Work in progress is kept in a private `.zpf-stage-…` folder beside its
  target, which the next operation that stages in that folder removes if
  7zpfm ended before it could; on a machine without an identity (Linux with
  no machine-id), it is left there. A few temporaries are made beside their target
  instead, and a process that ends early leaves them there: upstream's
  temporary archive (the archive's name followed by `.tmp`) when
  an archive is created or updated by path, as upstream leaves it; a copy
  made in a folder that is another filesystem's mount point inside the
  destination (`.zpf-extract-…`, `.zpf-copy-…`, `.zpf-link-…`); an archive
  updated through a working folder on another filesystem (`.zpf-update-…`);
  and, briefly, a hard link being made on macOS or a symbolic link given a
  new target (`.zpf-link-…`). A nested archive's private copy is in the
  system temporary folder and is removed without a report when its view
  closes, as upstream's temp folder is.
- Language selection is restart-based. The build verifies catalogue identities and
  the packaged catalogues; English source catalogues are not human-translated
  language packs.
- No download is offered for Linux on ARM64.

Unavailable commands are disabled in the application with a reason, or absent.
