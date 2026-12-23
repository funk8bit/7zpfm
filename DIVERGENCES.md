# Deliberate differences from 7-Zip File Manager

7zpfm aims to behave like 7-Zip File Manager (7zFM) 26.06, including how it
reports and recovers from errors: what it stops for, what it skips, what it asks
and what it leaves on disk. This file lists every place where 7zpfm behaves
differently on purpose, and why.

Two other documents cover related ground:

- [docs/limitations.md](docs/limitations.md): upstream features that have no
  Linux or macOS counterpart, or that 7zpfm does not offer yet.
- [docs/upstream-fixes.md](docs/upstream-fixes.md): defects in upstream code
  that 7zpfm corrects.

## Safety

- **Absolute pathnames asks before it writes outside the destination.** As in
  7zFM, Extract's Path mode has three choices. Full pathnames, the default, and
  No pathnames stay inside the chosen folder, whatever paths an archive stores;
  Absolute pathnames writes files stored with an absolute path to that path.
  When that is outside the chosen folder, 7zpfm says so before it writes
  anything: how many files, and the folders they go to, with links followed
  and hidden or direction-changing characters shown as codes. Cancel is the
  default, and leaves nothing behind. 7zFM writes them without a word. The
  question about each existing file is separate and still asked.
- **Absolute pathnames is not remembered.** The next Extract starts with Full
  pathnames; 7zFM starts with the mode used last. A choice that lets an archive
  decide where files go is made each time.
- **Absolute pathnames never follows an archive's own link.** Links that were
  on the way before the extraction (macOS's /tmp, Linux's /bin) are followed. A
  link the archive itself makes is not, so it cannot send a later file of the
  same archive to a place the question did not name: that file is listed and
  left out. A stored ".." part is dropped, as in 7zFM.
- **Permissions.** Extracted files keep at most their read, write and execute
  bits. Set-user-ID, set-group-ID and sticky bits are not restored.
- **macOS quarantine.** Everything extracted from a quarantined archive receives
  the archive's quarantine attribute, always. This takes the place of upstream's
  optional Zone.Identifier propagation on Windows. A source whose quarantine
  cannot be read is not copied or extracted: the item fails, naming the source
  and the reason, where 7zFM goes on without the zone information. See
  [docs/limitations.md](docs/limitations.md) for the details.
- **Opening files from archives.** Before an executable or script is handed to
  the system, 7zpfm asks first. For a symbolic link, what it leads to counts.
  Names disguised with direction-control characters or padding are refused
  before anything is handed to another program, also where 7zFM does not check
  them: View and Edit of a file on disk, Diff, and a folder opened outside. So
  is a name that was not UTF-8 (its bytes shown as escape characters, U+EF80
  to U+EFFF), which cannot be shown as it is, and one holding those characters
  itself, which cannot be told from it.
- **Split and Combine read only regular files.** A symbolic link chosen for
  Split, or found among Combine's parts, is refused and named before anything
  is written, as Test refuses one. 7zFM follows it.
- **Hashing special files and link loops.** A hash leaves out FIFOs and devices,
  and a link that leads back into a folder it is reached through (the folder
  the selection is in and those above it included), and lists each under
  "Errors", such a link in 7zpfm's words ("The link leads back into a folder
  that holds it"). 7zFM has no such files on Windows; its Linux counterpart
  would wait on a FIFO or read a device without end, and follows a looping
  link until the system refuses the path.
- **Archives open from regular files.** A device, FIFO or other special file
  is not opened as an archive (Open says it is not supported): before each
  change and each refresh, 7zpfm checks that an archive is still the file it
  opened, which a special file cannot show. 7zFM opens a disk
  (`\\.\PhysicalDrive0`) as an archive.
- **A FIFO or device is never read as a file.** One that a checksum file
  names is listed as not supported and the test goes on; one that took the
  place of a file after Add listed it is left out and listed, and one after a
  copy listed it stops the copy, which says so. Nothing waits on it, where 7zFM's Linux counterpart would wait on a
  FIFO without end.
- **Special files are left out of Add and copies.** A named pipe, device or
  socket, whether selected, inside a folder or reached through a link, is
  listed ("Not a regular file or folder") and left out by Add to Archive, a
  copy or move into an archive, and a copy or move between folders (Paste and
  a drop included), which go on with the rest; a move that left one out
  deletes no source, and with nothing else to add no archive is made. A move
  within one filesystem reads nothing, and moves them too. 7zFM has
  no such files on Windows; its Linux counterpart would open one and wait on
  it without end.

## Running out of memory

- **An operation that runs out of memory stops and says so.** Test and Extract
  of several archives end at that point, where 7zFM goes on to the next
  archive.
- **An archive whose payload cannot be opened for lack of memory is not shown
  as its outer archive.** When 7zFM cannot open the payload inside an archive
  (an .rpm, for example) because memory runs out, it shows the outer archive
  instead; 7zpfm reports running out of memory.
- **A 7z whose file list needs more than about half of the RAM does not open.**
  7zpfm says it ran out of memory, and Cancel works while a file list is unpacked.
  7zFM takes whatever the archive claims, so a file of a few KB can use up all of
  the memory, and Cancel waits.
- **An operation whose progress window cannot be made runs nothing.** When
  memory runs out before the window exists, 7zpfm says so and the operation
  does not start. 7zFM runs it without its window, with no Cancel, Pause or
  questions, and then says only "Progress Error".

## Starting

- **On macOS, 7zpfm stays open when the path it was opened with does not
  open.** Given a file that does not open as an archive, 7zFM says why and
  exits, and 7zpfm on Linux does the same. On macOS the application stays
  open, as macOS applications do: it says why, and the pane shows the folder
  holding the file. An archive opened from the Finder opens in the active pane
  of the running window, not in a new one.
- **On macOS, an option 7zpfm does not know is passed over with the argument
  after it.** macOS reads a `-Name value` pair on the command line as a
  setting for the program (`-AppleLanguages "(de)"` is one), so 7zpfm leaves
  every argument that starts with one `-` and a letter, and the argument after
  it, to the system, unless they come after `--`. A mistyped option and the
  path after it are passed over without a word, and the window opens on the
  folders it showed last. 7zFM takes its first argument as the path to open,
  whatever it is, and 7zpfm on Linux refuses an option it does not know.
- **A saved folder that does not open is said and replaced.** A panel's saved
  folder opens as far as it can, as in 7zFM: a part that is missing or cannot
  be read gives way to the folder above it. One that still does not open at
  startup (out of memory, a read error, a saved path inside an archive that
  does not open) is said, and the panel shows Volumes, as it does with nothing
  saved; after a cancelled password nothing is said. 7zFM says why and exits,
  and exits without a word after the cancel.
- **A corrupted settings file is named.** 7zpfm keeps every setting it can
  read, as 7zFM keeps each registry value it can read, and says once at
  startup that the settings file is corrupted, naming it. The settings it could
  not read are removed when settings are saved. A settings file that
  cannot be read at all, or that another version of 7zpfm wrote, is never
  overwritten: 7zpfm says so and uses the defaults, without naming each
  setting in the status line; `--reset-settings all`
  replaces it, and resetting part of it says that it cannot be read. 7zFM's
  settings live in the registry, and it says nothing.
- **On Wayland, and in the GTK window, the window opens where the system
  puts it.** 7zFM reopens its window where it closed. 7zpfm restores its
  size, its maximized state and its panels, but its position only where a
  program can place its window: Wayland lets none, and GTK 4 has no way to
  place one on any system. The position read is saved back unchanged when
  7zpfm closes.
- **Settings that cannot be saved are said at startup.** When the settings
  file's folder cannot be written, 7zpfm says so once at startup, naming the
  file, since every setting saved while it runs and when it closes would be
  lost. A save that fails when 7zpfm closes is not reported, as 7zFM reports
  none.

## Extraction

- **Questions come after the archive is read.** 7zpfm extracts into a private
  folder inside the destination and then moves the results into place. Questions
  about existing files are asked while moving them, so they come once the
  archive has been read rather than item by item as 7zFM asks them. Failing
  items are still listed, and everything else is extracted, as in 7zFM.
- **Cancelling.** What was extracted before the cancel is kept, as in 7zFM, but
  7zpfm asks nothing more: an item that would replace an existing file is not
  moved into place.
- **A file whose writing fails part way is not kept.** When writing an item
  fails part way (the disk fills, or the file is too large for its
  filesystem), extraction and copies out of an archive stop there, list the
  item with the reason and leave it out (an Extract of several archives goes
  on with the next, as 7zFM's does, unless the disk is full): nothing partial
  is left, and an existing file of its name stays as it was, unasked. What was
  extracted before it is kept. 7zFM asks about the existing file first,
  deletes it, and keeps the partial file.
- **Modes and times that cannot be set are listed.** On a filesystem that does
  not keep them (FAT, some network or FUSE mounts), extraction and copies still
  write the data, as 7zFM does, but 7zpfm lists each item whose mode or time
  could not be set, with the reason, and counts it under "Errors"; a move then
  keeps its sources. 7zFM ignores times it cannot set, and a copy ignores modes
  too. A folder that already existed keeps its own mode and times, as in 7zFM.
- **A link where Extract makes a folder of its own.** The folder that Extract
  to "name/" makes for an archive, and in Extract's folder the one a '*' names
  after each archive and those typed below it, are never reached through a
  symbolic link: a link already in their place is refused, with the reason.
  7zFM follows it. Any other folder you choose or type is followed through its
  links, as 7zFM follows them, with the system's own checks on links.
- **A relative folder in the Extract dialog.** A relative folder typed in the
  Extract dialog is taken relative to the folder the dialog proposed; 7zFM
  takes it relative to its own working folder, which it does not show. The
  Split File and Combine Files dialogs take a relative output folder the same
  way, and an empty one as the folder proposed.
- **Hard links across a mount point become copies.** When names of one file in
  an archive are extracted on both sides of a mount point inside the
  destination, each name on the other filesystem gets its own copy of the data.
  7zFM cannot make such a link and lists the name ("Cannot create hard link").

## Adding to an archive

- **An empty archive name is refused.** Add to Archive reads the name as 7zFM
  does (relative to the folder, the format's extension added to a name without
  a dot, missing folders made), but an empty name, or one that ends with "/",
  is an "Incorrect archive path". 7zFM makes a file named ".7z" in the folder.
- **Files are compared before they are deleted.** With "Delete files after
  compression", 7zpfm extracts the new archive into a private folder beside it
  and compares every file before deleting any source. That needs the files'
  size free beside the archive; when it is not, or anything differs, every
  source is kept and listed with the reason. 7zFM deletes the sources once the
  archive is written.
- **Synchronize asks before it removes items.** Adding to an existing archive
  with the update mode Synchronize removes the archive's items that are not
  among the inputs, so OK asks first, with No as the default; an answer of No
  leaves the dialog open. 7zFM goes ahead. Every other update mode goes ahead
  as in 7zFM.
- **An archive named by a link is not updated.** When the archive named is a
  symbolic link, or another special file, Add to Archive names it and changes
  nothing; an archive opened through a link to it offers no changes either
  (Rename, Delete, Create Folder, Comment). 7zFM puts the new archive in the
  link's place, as a file: the link is lost, and the archive it led to stays as
  it was, without the change.
- **An archive is not made inside what it adds.** When the archive named lies
  inside a selected folder or a folder a selected link leads to, or is one of
  the selected files, Add to Archive names the item and makes nothing. 7zFM
  goes ahead.
- **A working folder inside what is added is not used.** When the working
  folder that Options sets, or the system's temporary folder, lies inside a
  selected folder or a folder a selected link leads to, Add to Archive makes
  its temporary archive beside the archive instead, so the temporary is never
  read as an input. 7zFM makes it in that working folder, after its scan.
- **Nothing left to add makes no archive.** When every input is left out (one
  that has gone since it was chosen, or that cannot be read), Add to Archive
  lists each, says "No supported input remains; no archive was created or
  updated" and writes nothing. 7zFM makes an empty archive.
- **A file that changes while it is added is listed.** It is archived as it was
  read, as 7zFM archives it, and listed ("Changed during compression; the source
  was kept"), as what was read may be part old and part new; Delete files after
  compression then deletes nothing. 7zFM says nothing.
- **An access time that cannot be kept is listed.** "Do not change source
  files last access time" uses Linux's O_NOATIME. A file 7zpfm may not open
  that way (one another user owns) is compressed as 7zFM compresses it, opened
  again without the option, and listed with "Cannot preserve the access time"
  and the reason; the archive is made. 7zFM says nothing.
- **A link back into its own folder is left out.** Add to Archive, and a copy
  or move into an archive, follow symbolic links as 7zFM does (unless "Store
  symbolic links" is checked for tar or wim): a link is stored as what it
  leads to. A link that leads back into a folder it is reached through (the
  folder the selection is in and those above it included) is left out and
  listed in 7zpfm's words ("The link leads back into a folder that holds it"),
  and a FIFO or device, which a link may lead to, is left out and listed, as
  any special file is. 7zFM enters such a link again until the system refuses
  the path, in the system's words for a loop ("Too many levels of symbolic
  links"), storing the tree once more at each level, and reads a FIFO or
  device without end. A chain of links the system refuses to follow is listed
  in those words, as 7zFM lists it.
- **A followed link is deleted, never what it leads to.** With "Delete files
  after compression", and in a move into an archive, a link that was followed
  is deleted itself, once what it leads to is found in the archive; what is
  reached through a link to a folder is kept, and "Delete files after
  compression" lists it as kept. 7zFM deletes the files inside a linked folder
  through the link, and keeps the link and the emptied folder.
- **Creation time is the birth time.** "Store creation time" stores when each
  file was created (its birth time). A file the system gives none for (some
  Linux filesystems) is stored with its inode change time, the time 7-Zip's
  own Linux and macOS code stores for every file, and listed with "Creation
  time is unavailable"; the archive is made. When an archive that already
  holds creation times is updated without the option set, they are kept for
  new files, as 7zFM keeps them; a file without a birth time then gets its
  change time.
- **In the GTK window, Browse asks before it names an existing archive.**
  Add to Archive's "..." is GTK's save chooser, which asks whether to replace
  a file that exists before it gives the name back; the archive is
  then updated, not replaced, whatever that question says. 7zFM's chooser asks nothing. GTK 4's save chooser always
  asks, and has no way to be told not to.
- **In the GTK window, Browse offers no format's filter.** Add to Archive's
  "..." offers the archives of every format, which it opens with, and all
  files; the format then follows the extension of the name chosen, as 7zFM's
  does with either of those. 7zFM's chooser also offers one filter for each
  format and opens with the selected format's: a name chosen with it, or
  with another format's, gets that format's extension when it has none of
  its extensions, and selects that format. In the GTK window a name chosen
  without an extension is taken as it is, and the format stays. GTK 4's only
  file chooser that is not deprecated (GtkFileDialog) never says which
  filter was chosen, at GTK 4.14 or later, through GTK's own chooser or the
  desktop's portal; the choosers that do say (GtkFileChooserNative and the
  other GtkFileChooser types) are deprecated since GTK 4.10. Asking the
  desktop's file-chooser portal directly would say it only where a portal
  runs, leaving this difference everywhere else.
- **Parameters hold at most 4096 bytes.** Add to Archive's Parameters text is
  saved with the settings and read back, so OK refuses longer text and says
  why; 7zFM takes any length. Every word within it reaches the compression as
  7zFM passes it (see docs/limitations.md).
- **Compress shared files is checked and disabled on Linux.** Linux always lets
  one program read a file another is writing, so there is nothing to choose; a
  tip says so. In 7zFM the box opens files that another program has open for
  writing.

## Changing an archive

- **A change that cannot fit stops before writing.** Deleting, renaming,
  commenting, making a folder or copying into an archive writes the changed
  archive once, in a private folder beside the archive, and then puts it in
  place, as 7zFM writes its temporary archive beside the archive (or in the
  working folder that Options sets). A change that keeps every item first
  checks that the archive's size is free there, and in that working folder,
  and when it is not, stops before writing the changed archive, naming the
  archive; so does data copied into the archive that cannot fit beside it.
  7zFM finds a full disk while writing. A folder in which the archive cannot
  be changed is named before anything is written.
- **A cancelled change is not listed again.** When Rename, Create Folder,
  Create File or Comment in an archive is cancelled, the panel stays as it
  was: the archive is written whole or not at all, so nothing changed. 7zFM
  lists the panel again after any result, a cancel included.
- **An archive with data after its end offers no changes.** Such an archive
  is not changed, as in 7zFM, and its File menu's changes (Rename, Move To,
  Delete, Create Folder, Create File and Comment) are disabled, as for a volume
  set; a copy into it is refused in the words upstream's update uses for it,
  "There is some data block after the end of the archive". 7zFM offers the
  changes, a copy into it among them, and then fails them as not implemented.
- **Create File is disabled in an archive.** 7zpfm, as 7zFM, cannot make a
  file in an archive, so Create File is disabled in an archive's view and its
  key says "Operation is not supported." before any box. 7zFM offers it there,
  asks for the name and then fails it as not implemented.
- **A folder is not made where an item is.** Create Folder in an archive
  refuses a name an item there already has, a file's as well as a folder's,
  and a name below a file. 7zFM refuses only a folder that exists, so it makes
  a folder of a file's name beside the file, or a folder below a file.
- **A WIM holding a path its handler cannot give is not changed.** The WIM
  handler gives an item deeper than 4,096 levels, or whose path is 32,768
  characters or longer, the path `[LONG_PATH]/[LONG_PATH_ITEM]` (the panel
  lists it by its own name), and its update writes every item it keeps back
  under that path: 7zFM's Rename, Delete, Create Folder, Add or copy into
  such an archive loses those items' folders, and says it succeeded. 7zpfm
  refuses every change to such an archive; it can still be read, copied out
  of and tested.

## Comments

- **The comment file is replaced, not written in place.** Comment on a file
  or folder on disk keeps it in the folder's descript.ion, written as 7zFM
  writes it (sorted, a name with a space in quotes, CRLF, a UTF-8 BOM unless
  all ASCII), but as a new file renamed over the old one. The new file keeps
  the old one's permissions, and its owner and group where the user may give
  them; its other links, extended attributes and access lists are not kept,
  and in a folder the user cannot write to the file cannot be changed, where
  7zFM writes it in place. 7zpfm never writes through a descript.ion that is
  a link, nor over one it cannot read whole as UTF-8 text or cannot write to,
  where 7zFM writes over it and loses or changes the comments in it; it says
  why instead. A name the file cannot hold (with a quote, a tab, a line
  break, or a space at either end, or another item's name in other letter
  case, which descript.ion does not tell apart) takes no comment, and a line
  break typed in a comment becomes a space. A comment left as it was
  proposed keeps what another program stored after it (after a 0x04
  character), which 7zFM drops; nothing is written when nothing changes,
  where 7zFM writes the file anyway. The file is read again as the comment is
  written: the item takes the comment in the box, and the other items keep
  what another program wrote while the box was open; 7zFM writes the comments
  it read before, losing that.

## Links

- **A file or folder is not turned into a link.** Link gives a symbolic link
  already at "Link from" its new target, and an empty "Link to" removes it, as
  in 7zFM. Any other item there is refused, with the reason; 7zFM turns an
  empty file or folder there into a link. A link removed goes: on Linux and
  macOS it holds nothing else, where 7zFM leaves an empty file or folder.
- **A hard link's relative target.** A relative "Link to" of a hard link is
  taken from the link's folder, as a symbolic link's target is. 7zFM takes it
  from its own working folder, which it does not show.
- **Link lists the panel again.** After Link, the panel it ran from is listed
  again, so the link shows at once. 7zFM lists it again only when its Link
  column is shown.

## Splitting and combining

- **Output that cannot fit is refused first.** Split and Combine check the
  destination's free space for the whole output before writing anything, and
  name the folder when it cannot fit. 7zFM writes until the disk is full.
- **An incomplete file is removed.** When Split or Combine stops on a failure
  or a cancel, the volume or combined file it was writing is removed: it is
  invalid, or the user chose not to finish it. Completed volumes stay. 7zFM
  leaves the incomplete file.
- **The panel is listed again.** After Split or Combine, the panel it ran
  from is listed again, its marks and focus kept, so the new files show at
  once, also where Auto Refresh is off or cannot watch the folder. 7zFM lists
  nothing again and leaves that to Auto Refresh.

## Hashing

- **A damaged archive member is left out of the sums.** When hashing items
  inside an archive, a member that fails its check is listed and counted under
  "Errors", and its data is not added to the sums, as a file that fails to read
  is not. 7zFM adds whatever it decoded for that member.
- **Each file's sum is listed too.** After a hash of a folder or of more than
  one file, the "Checksum information" list has 7zFM's rows (Errors, Name or
  Folders and Files, Size, and the sums over everything), then a row for each
  file with its sum. 7zFM shows a file's own sum only for a hash of one file.

## Folder sizes

- **Running out of open files or memory stops the count.** When 7zpfm adds up
  a folder's size and runs out of open files or memory, it stops and says so,
  where 7zFM counts what it could not read as empty. A folder inside it that
  cannot be read counts as empty, as in 7zFM.
- **View (F3) shows its progress and can be cancelled.** View on folders
  counts their sizes as 7zFM's does; a count that takes more than half a
  second shows a window with Cancel, where 7zFM's window stops responding
  until the count ends. A selected folder that cannot be counted is named
  with its reason and the others are still counted, where 7zFM shows it as
  empty. The count does not enter links to folders, where 7zFM on Windows
  counts what a folder link leads to.

## Auto Refresh

- **An open archive is refreshed too.** With Auto Refresh on, 7zFM reloads
  filesystem folders only. 7zpfm also reloads an open archive when its file is
  changed, replaced or removed. Refresh lists an archive as its file now is;
  7zFM lists the archive it has open.
- **Flat View is refreshed by its subfolders too.** 7zFM watches only the
  folder itself, in flat mode as well, so a change inside a subfolder waits
  for the next refresh. 7zpfm also watches the subfolders a Flat View lists,
  and the folders expanded in Tree view: all of them on macOS, and on Linux
  the 1,000 nearest the top, because watches there are a limit shared by
  every program the user runs; past that, the panel says so beside the
  selection count. On Linux a subfolder is watched once it has been listed,
  so the panel lists the Flat View, or the tree after an expansion, once more
  as it starts watching new ones, after as long as the listing took: a
  change made while they were first read is not missed.
- **A change is shown sooner, and a slow refresh is not repeated at once.**
  7zFM looks for changes once a second. 7zpfm refreshes 0.18 seconds after a
  change; after a refresh that took longer than that, it waits as long as
  that refresh took, so a large folder that keeps changing still leaves the
  window free at least half the time.
- **A refresh that fails keeps the list.** When the panel cannot be listed
  again, it keeps the rows it showed, as they were listed, and its status line
  says they are stale, until a refresh succeeds or another folder is opened.
  Refresh also says why in a box, as 7zFM's does; Auto Refresh says it in the
  status line only. 7zFM empties the list, and its Auto Refresh says why in a
  box too.
- **An archive changed since it was listed takes no command.** When another
  program changes the file of an archive a panel shows, even its mode or its
  times alone, the panel's rows are the archive as it was listed: they keep
  their names and cells, its item commands but Properties are disabled, and
  a key or Enter on its items says why, until it is listed again (Refresh,
  or Auto Refresh when it sees the change). 7zFM keeps the archive open and
  its file from being written, and goes on with the archive it has open.
- **A folder that has gone is shown empty, and watched.** When another
  program removes the folder a panel shows, the panel lists nothing and its
  status line says why; once the folder is made again it is listed again, as
  7zpfm also watches the folder above. 7zFM says so in a box and empties the
  list.
- **Auto Refresh is kept.** Turned off, it stays off at the next start; 7zFM
  starts with it on each time. 7zFM keeps the View menu's list modes and
  toolbars, and someone who turns Auto Refresh off, for a slow network folder
  say, wants it off the next time as well. A kept value that cannot be read leaves it
  off, and the panel's status line says so; a settings file that cannot be
  read at all gives the default, on.

## Moving and deleting

- **Typed archive destinations.** In the Copy and Move dialog, a path to an
  existing archive ending in '/', a folder inside one, or an archive's name
  for several items copies or moves the items into that archive. 7zFM uses an
  archive only when it is the other panel's current folder; a typed archive
  path fails there when it tries to make folders. One item on disk typed onto
  an existing file's name, an archive's too, replaces that file after asking,
  as in 7zFM. One item of an archive's view typed onto an existing archive's
  name goes into that archive, as several items do; 7zFM takes the name as a
  folder to make there, and nothing is written. A relative path typed in an
  archive view resolves inside that archive.
- **Copy to Same and Move to Same act on items on disk.** In an archive's
  view, Shift+F5 and Shift+F6 say "Operation is not supported." (macOS:
  Copy to Same… and Move to Same… are unavailable) before any dialog; 7zFM
  opens the dialog with the item's name and then cannot make the item's folder
  inside the archive's path. Nothing is copied or moved either way.
- **A copy or move into one of its own folders does nothing.** Typing a
  selected folder, or a folder inside one, as the destination is refused with
  7zFM's message before anything is copied. 7zFM copies the items before that
  folder first, then stops, and keeps that destination in the Copy dialog's
  list; 7zpfm keeps only a destination it takes.
- **The dialogs' lists keep fewer long paths.** The Copy, Add and Extract
  dialogs list the destinations used before as 7zFM's do, but a path longer
  than 4096 bytes is not kept, and each list keeps only as many of its newest
  entries as fit in 16 KiB, so that the lists cannot fill the settings file;
  7zFM keeps 20 of any length (16 for Extract). Folders History does not keep
  a folder whose path is longer than 4096 bytes either (a folder deep in an
  archive), and such a folder cannot be bookmarked: the bookmark is refused;
  7zFM keeps any.
- **A copy goes on past an item that has gone.** When an item you chose has
  gone since the panel listed it, Copy To and Move To list it and copy the
  rest, in the folder view and in Flat View, as 7zFM's drop goes on; 7zFM's
  Copy To stops there.
- **A move that copies and left anything out deletes nothing.** A move within
  one filesystem renames its items, as 7zFM's does. One to another filesystem,
  or out of an archive, copies the items and then deletes the sources; when it
  skips or fails an item (one it cannot read, one that has gone since you chose
  it, a damaged one, a file you chose not to replace, or one whose name clashes
  as described below), it keeps every source and lists why. Files pasted from
  another program's folders, or dropped from another 7zpfm window, move one
  folder at a time: once a folder's part keeps its sources, the parts after it
  are copied, so nothing left out is lost. 7zFM deletes the sources it did copy.
- **Replacing a file.** When you choose to replace a file during a copy or
  move, the new copy is written beside it and then takes its place, so a copy
  that fails part way leaves the existing file as it was. 7zFM deletes the
  existing file before it copies, so a copy that fails part way has already
  removed it.
- **The replace question shows one icon for every item.** The question asked
  before an existing item is replaced shows one generic file icon beside both
  items, folders included: 7zpfm does not look into the files to find their
  icons. 7zFM shows each file type's own icon, and an .exe's or .ico's own.
- **Moving out of an archive.** Move (F6), or Cut and Paste, from an archive
  extracts the items and then deletes them from the archive, after asking
  first, naming the archive that will change and listing the items below
  the question. 7zFM refuses with "Not
  implemented". An archive inside an archive is excluded, and so is a move
  into one: such an archive changes only when you leave it (see below), and a
  move would delete its sources before that.
- **Delete asks before the Trash.** Delete asks 7zFM's question ("Are you sure
  you want to move 'name' to the Trash?", or the folder's or the items'
  wording) before it moves the items to the Trash; 7zFM leaves that question
  to the system. Return answers Yes there, as in 7zFM. The questions of a
  permanent delete (Shift+Delete, or Delete in an archive) have No as their
  default answer, so Return deletes nothing that could not be brought back;
  7zFM's default is Yes.
- **Delete to the Trash runs in 7zpfm's progress window.** Delete moves the
  items to the Trash one at a time in 7zpfm's own progress window, with Pause
  and Cancel as in its other operations; a Cancel leaves the items not yet
  moved where they are. 7zFM hands the selection to the system, which moves
  the items and shows its own progress. The Trash calls 7zpfm uses show
  nothing: on Linux its own freedesktop Trash code, on macOS the system's call
  for one item.
- **Delete can delete permanently.** Options > Folders > "Move deleted files to
  Trash" off makes Delete (without Shift) delete permanently, as the system's setting for the Recycle
  Bin does for 7zFM; a value that cannot be read leaves the Trash on.
- **A permanent Delete keeps mount points.** A volume mounted inside a folder
  that is deleted permanently (a disk image, a drive, or on Linux a bind
  mount) is never entered, as 7zFM never enters a mounted folder: what is on
  it stays, everything else goes, and Delete fails, saying the device is busy.
  A selected mount point is kept the same way. A move to another filesystem,
  which copies and then deletes its sources, and Delete files after compression
  keep every source when one holds a mount point, and name it; within one
  filesystem a folder moves with what is mounted in it, and a mount point
  itself is copied and kept. 7zFM removes a mounted folder's
  mount point, which Linux and macOS refuse while it is mounted. Linux before
  5.8 cannot tell a bind mount of the same filesystem, and goes into it, and
  takes a btrfs subvolume for a mount point.
- **The panel an operation wrote into is listed again.** After a paste or a
  drop, the panel the items went into is listed again; after Add to Archive,
  Extract, a checksum file or Email, the panel it ran in. Marks and focus are
  kept, so the new files show at once, also where Auto Refresh is off. 7zFM
  leaves that to Auto Refresh.
- **Flat View's delete question does not name a folder's contents.** Deleting
  a folder row in an archive's Flat View removes that entry alone, as 7zFM's
  does, and what was in it stays. The question for one folder is therefore an
  item's; 7zFM asks about the folder "and all its contents".

## Archives inside archives

As in 7zFM, an archive opened inside another archive is a private copy: changes
made inside it change only the copy, and leaving it asks "File '…' was
modified. Do you want to update it in the archive?" Yes writes it into the
enclosing archive; No leaves that archive as it was.

- **Yes and No only.** 7zFM also offers Cancel, which does what No does, so
  7zpfm leaves it out.
- **A move that does not open keeps the levels.** When the folder a move goes
  to does not open (a password declined, an archive that cannot be read), the
  panel stays in the archive inside an archive with its changes, and the next
  move out asks again. 7zFM closes the levels before it opens anything,
  deleting a copy the user did not update.
- **Typed destinations.** Copying into an archive inside an archive by typing
  its path as the destination writes the change up through each enclosing
  archive when the copy finishes, since no panel holds that archive to ask
  about it later. Where the other panel shows such an archive, a folder typed
  below the one it shows goes into the copy that panel holds, which asks as
  it is left, and a move there is refused, as into the panel's folder itself.
  A path inside an archive's private copy, in the system's temporary folder,
  is refused with "Operation is not supported."; 7zFM takes it as any other
  path, and what it copies there goes with the copy when the archive is
  left.
- **Properties name the archive by its path.** The Properties of an archive
  inside an archive name it by its path in the enclosing archive, as the
  panel shows it; 7zFM names its temporary copy, which is gone once the
  archive is left.

## Editing files from archives

- **You say when you have finished with the file.** After View, Edit, Open
  Outside or Diff of an archive member, 7zpfm asks you to close the file in the
  other application and confirm before it checks the copy for changes. 7zFM
  watches the editor's process; on Linux and macOS the program that opens a
  file often returns before the document is closed, so its end does not mean
  the file is done. With "Show this next time" unchecked, 7zpfm takes the
  program's end for the end of its use, as 7zFM does, once the program has run
  2 seconds or more; a program that closed sooner handed the file on, and the
  notice still shows, without its check box. So it does after macOS's `open`
  (TextEdit, the default editor), which always hands the file on.
- **A failed update is not listed again.** When an edited copy cannot be
  written back into its archive (the archive was changed or replaced
  meanwhile, or the write failed), the archive is as it was: the panel stays
  as it is, and the copy is kept and named. 7zFM lists the panel again after
  any result.
- **Diff also compares files inside archives.** 7zFM's Diff works only in
  folders on disk; inside an archive it says the operation is not supported.
  7zpfm extracts the two files to a temporary folder and passes those to the
  diff program; a folder there is refused before anything is extracted. On disk, 7zpfm passes the selected items as 7zFM does: folders
  as they are, and the same name in the other panel's folder whether or not it
  is there. A copy the diff program changed is asked about: Keep Recovery keeps
  it, Discard Changes removes it; nothing is written back. Without two items to
  compare, 7zpfm says what Diff needs, where 7zFM does nothing.

## Passwords

- **A remembered password that fails is asked about once.** An open archive
  keeps its password for the items inside it, as in 7zFM. When that password
  fails for another item, as in a zip whose files have different passwords,
  7zpfm asks for the right one once and starts the operation over; 7zFM's
  panel tries only the password it keeps, so such an item cannot be opened
  until the archive is closed and opened again. The answer serves that
  operation, or, when it opened an item (Open, View, Edit, an archive
  entered), it is kept for the archive. A password you type for an operation
  is asked for once and, when wrong, reported, as in 7zFM.
- **The other panel shares an archive's password.** When Alt+Left or
  Alt+Right shows a folder of an archive this panel has open in the other
  panel, the other panel keeps the password the archive was opened with, so
  its folders and operations ask nothing. 7zFM's other panel asks for it again
  at each operation there, which protects nothing: it is the same archive, in
  the same window, and this panel already holds the password.
- **Opening an archive with a wrong password launches nothing.** When Open
  meets an archive that does not open with the password you type, 7zpfm says
  "Cannot open encrypted archive '…'. Wrong password?" and stops. 7zFM then
  hands the file to the program associated with its type, which has no use for
  an archive it cannot open either.

## Language

- **Every message is in your language.** 7zFM shows some of its messages in
  English whatever the language: those of extraction and archive updates
  ("Cannot create folder", "The file is read-only" and others), the size unit
  in its memory question and the drive types in its drive list's Type column.
  7zpfm translates them, and the system's reason inside them, as well as
  units, Volumes' Type column and the command-line usage and errors. A rare
  system error with no wording of its own keeps the system's English text.
  The line `--version` prints and the records `--reset-settings` prints stay
  in English, because scripts read them.
- **The Language page offers "Automatic (system locale)".** 7zFM lists
  English and its language files. With no language saved it follows the
  system's language, but once one is chosen its page has no way back. 7zpfm's
  first entry follows the system's language again.
- **The Language page counts messages.** Below the list, 7zFM counts the
  selected language file's lines against its English file (en.ttt), shows the
  file's comment lines and lists its missing and extra lines by number. 7zpfm
  counts the catalogue's messages against its English template, says how the
  catalogue was made, and names its missing and extra messages by context and
  text.
- **A language that cannot be loaded is said at startup.** When the catalogue
  of the language 7zpfm would start in (the saved one, or the system's) is
  there but cannot be read, 7zFM starts in English without a word, and names
  the file ("Error in Lang file") only when its Language page opens. 7zpfm
  shows that box at startup too, naming the catalogue and why, each time it
  starts until the catalogue can be read.
- **In the GTK window, GTK's own words follow the system's language.** The
  file chooser, a text field's menu and a list's search box are GTK's, in the
  language the system gives programs (`LANGUAGE`, `LC_MESSAGES`, `LANG`), not
  the Language page's, as 7zFM's Windows dialogs follow Windows' language;
  7zpfm's own words follow the page. Making GTK's follow it would take the
  `LANGUAGE` variable, which every program 7zpfm starts would inherit, or a
  change of the whole process's locale. Qt's window loads Qt's own words for
  the page's language where the system has Qt's translations for it.
- **In the Qt window, Qt's own words come from the system's Qt.** A text
  field's menu and Qt's other words follow the Language page where the
  system's Qt has its translations for that language (`qtbase_<lang>.qm` in
  its translations folder), as GTK's words come from the system; where it has
  none they stay in English and the language still loads. 7zpfm's own words,
  and the buttons of its boxes, follow the page either way: its catalogues are
  inside the executable, Qt's are not.
- **A right-to-left language lays the windows out right to left.** In Arabic
  or Hebrew 7zFM keeps its windows left to right, only its texts running
  right to left. 7zpfm mirrors every window and dialog for a right-to-left
  language, Arabic the one it ships: controls, columns, menus and the
  panels' own lists from the right, the arrow keys and scrolling with them.
  Paths, names, sizes, dates and other data keep their left-to-right order
  inside the mirrored layout, so a path's first '/' stays at its left; the
  words around them run right to left. The Qt and GTK windows show a
  dialog's list of names and paths (Copy's, Combine's) at the left as one
  left-to-right block, as the macOS window does.

## The panels

- **Show real file icons is on until it is turned off.** 7zFM's default is
  off, and its off still shows each file type's own icon; 7zpfm's off shows
  one icon for every file and one for every folder, so 7zpfm starts with it
  on. Full row select is off, as in 7zFM.
- **The time format is kept.** The View menu's time level and UTC are saved
  and used at the next start; 7zFM starts at minutes in local time each time,
  though it keeps the View menu's list modes and toolbars. 7zpfm keeps them all.
- **The status line shows the free space.** Below each panel's status bar,
  the free and total space of the volume that holds the panel's folder (an
  archive's own file; in Volumes the focused volume), in 7-Zip's own units
  ("465 GB available / 931 GB total"; MB below about 98 GB). 7zFM shows free
  space only as columns of its drive list.
- **Volumes show every volume's details.** Volumes list each mounted volume
  by its path, with 7zFM's drive columns (Total Size, Free Space, Type, Label,
  File System, Cluster Size) for removable volumes too; 7zFM leaves the label,
  file system and sizes of removable drives and CD-ROMs blank, so as not to
  wait on a drive without media, which a mounted volume never is. Network
  volumes show only their Type and File System, where 7zFM reads a network
  drive's sizes too: a server that has gone away would stall the window.
- **Volumes offer no 7-Zip entries, copies or changes.** 7zFM's context menu
  and File menu offer its 7-Zip entries (Add to archive, Add to "C_.7z", the
  email entries, CRC SHA) for a drive selected in Computer, and write the
  archive or checksum file into the drive's own root. 7zpfm offers none for a
  volume, and its File > CRC is disabled there: for `/` they would write into
  the system's root and read every mounted filesystem. Copy To, Move To,
  Rename, Delete, Comment, Create Folder, Create File and Link are disabled
  for a volume too, and the keys of the changes say the folder is read-only;
  7zFM offers them for a drive and then fails each, Link at once as not
  supported and the others after their dialog or question as not implemented
  (Copy To and Move To having made the destination folder). Open the volume
  and select its items for the same result.
- **A drop of temporary files proposes the home folder.** Files dropped on the
  window outside the panels while the panel shows no folder on disk make an
  archive in the folder of the first file; when that is the temporary folder
  (items dragged out of an archive in 7zpfm itself), Add to Archive proposes
  the home folder, where 7zFM proposes C:\.
- **Archive items dragged from another program.** On Linux, items an archive
  program drags without extracting them first (KDE's Ark, or another 7zpfm
  window) are extracted where they are dropped onto a folder on disk, as 7zFM
  takes items dragged from another 7-Zip window, and refused elsewhere; 7zFM
  makes an archive of what another archive program drags. On macOS another
  7zpfm window's archive items, which are promised instead of named, are
  refused.
- **A right-button drag from another program shows no menu.** 7zFM shows its
  drop menu (Copy, Move, Add to archive..., Cancel) for any drag made with the
  right mouse button. A drag from another program does not say which button
  made it (X11, Wayland and macOS carry none), so 7zpfm shows the menu for
  drags started in 7zpfm and takes another program's as made with the left
  button.
- **Tree view.** A fifth list mode, after Details (View > Tree View, Ctrl+5;
  Command+5 on macOS), which 7zFM does not have: Details' columns, with each
  folder's contents shown below its row when it is expanded, so that items of
  several levels can be selected for one command. A folder expands with the
  toolkit's indicator or Right, and collapses with it or Left; Alt with a click
  on the indicator (Option on macOS; a desktop that keeps Alt with a press for
  moving windows takes it first), or the View menu's and the context menu's
  Expand All and Collapse All, act on everything below the folder. An
  expansion that takes a while shows a progress window that can be cancelled,
  leaving the tree as it was. So does a folder listed again with the folders
  expanded there (a refresh, the panel coming back to it, Tree view turned
  on): Cancel leaves the panel as it was, and says nothing. Folders on disk
  and folders inside an open archive expand; links to folders, archive files
  and Volumes do not, and Enter opens them as before; Enter on a folder makes
  it the tree's top. An item inside a selected folder is acted on once, with
  its folder. Select All, Select and Deselect by mask and Invert act on the
  rows shown. Selected items stay selected when their folder collapses, and
  the status bar counts them; Delete, Move To, Cut, a drag that moves and Add
  with "Delete files after compression" first ask whether to include them
  (Yes, No: only the rows shown, Cancel), and another program is offered such
  a drag as a copy only. Expansions are remembered per folder for the session.
  Items from a folder on disk arrive under their own names and items from an
  archive keep their folders, as Flat View's do; Flat View does not apply in Tree view and applies again in the other modes. The
  mode is saved as list mode 4, which 7zFM and older 7zpfm read as Details.
- **Flat View's listing can be cancelled.** A Flat View of folders on disk
  that takes more than half a second to list shows a window with Cancel, as
  Tree view's expansions do: when Flat View is turned on, when the panel is
  refreshed, and when another folder is opened in it. Cancel leaves the panel
  as it was, its rows as they were listed, even after a change made in it,
  and says nothing. 7zFM lists it without a window and does not respond until
  the listing ends.

## Commands and keys

- **Help is a built-in guide.** F1 and each dialog's Help show built-in
  guidance that works offline. 7zFM opens its local manual (7-zip.chm), which
  7zpfm cannot ship from its sources. On macOS the Help menu's first item
  (F1) reads "7zpfm Help", as macOS applications name their guide; 7zFM's
  reads "Contents...".
- **About calls the x64 architecture x86_64.** The About box names the
  processor architecture as Linux and macOS name it: x86_64 on Intel and AMD
  processors, where 7zFM says x64. On Arm both say arm64.
- **A configured program's arguments are split here.** As 7zFM, the View,
  Editor and Diff commands in Options name a program in double quotes when it
  has arguments, and are otherwise the program's path as a whole, spaces
  included. Windows hands the rest of the line to the program, which splits it
  itself; 7zpfm runs the program without a shell and splits the rest into its
  arguments: spaces separate them, double quotes group them, and \" and \\
  stand for " and \. Each file handed to it is an argument of its own, after
  them. The Editor page's "..." shows every file, where 7zFM's
  lists programs (*.exe) only.
- **On Wayland, the Qt pre-6.11 download gives a program no token.** On Wayland
  a program whose window is already open comes forward only with a token from
  the program that started it. After View, Edit, Diff, Open or Open Outside in
  that download such a program takes the file and may stay in the background,
  where 7zFM's programs come forward on Windows: Qt's public interface for asking
  for a token came with Qt 6.5, and that download is built against Qt 6.2.4. The
  Qt 6.11+ download and the GTK download give a token on Wayland, and on X11
  every download gives one.
- **A change's key that cannot run says why.** Delete, Rename, Create Folder,
  Create File, Comment and Move To by their keys, where they cannot run, say
  so in a box as 7zFM's do, naming the operation and the reason (a read-only
  format, a volume set, an archive another program changed); 7zFM says
  "Operation is not supported.", the folder and "Read-only". With nothing
  selected or focused the key does nothing, where 7zFM first says the folder
  cannot be changed. Enter on an item that cannot be opened says why too.
- **Name and comment boxes have no list.** Create Folder, Create File and
  Comment take one line of text, without the drop-down button 7zFM's boxes
  show: 7zFM puts nothing in that list, so the button opens an empty one.
- **7zFM's version-control commands are absent.** 7zFM adds Ver Edit, Ver
  Commit, Ver Revert and Ver Diff to the File menu when its registry names a
  version-control folder (`FM\7vc`) and a Diff program is set; nothing in its
  Options sets that folder, and the commands lock a file with the Windows
  read-only attribute. 7zpfm has none of them.
- **Ctrl+L takes the path box.** 7zFM's Alt+F1 and Alt+F2 move to the left
  and right panel's path box and drop its list down; 7zpfm does the same
  (Option+F1 and Option+F2 on macOS), but KDE Plasma and GNOME keep both keys
  for themselves unless they are freed in the desktop's settings. Ctrl+L
  (Command+L on macOS, also View > Folder Address there) moves to the current
  panel's path box, without dropping its list down.
- **View keys use Command on macOS.** 7zFM's Ctrl+1 to Ctrl+4 (Large Icons,
  Small Icons, List and Details) and 7zpfm's Ctrl+5 (Tree View) are Command+1
  to Command+5 on macOS, and 7zFM's Ctrl+F3 to Ctrl+F7 (sort by Name, Type,
  Date, Size and Unsorted) are Shift+Command+F3 to Shift+Command+F7, also in
  Delete Temporary Files' list. macOS keeps Control+F3 (the Dock) and
  Control+F7 (keyboard navigation) for itself and turns VoiceOver on with
  Command+F5, and Apple's guidelines ask applications to use Command. A keypad
  digit is no view's key, as in 7zFM.
- **Command+Y is View on macOS too.** On a Mac's keyboard F3 is Mission
  Control unless Fn is held or the function keys are set to be standard ones,
  so View, which also counts the sizes of folders, takes Command+Y, Quick
  Look's key in Finder, beside F3.
- **List keys use Option+Command on macOS.** 7zFM's Ctrl with Up, Down, Home
  and End (and Left and Right outside Details), which moves the focus and
  keeps the marks, is Option+Command with the key on macOS, and its
  Ctrl+Space, which marks or unmarks the focused item, is Option+Space:
  macOS keeps Control with the arrows (Mission Control, application windows,
  Spaces) and Command with Space (Spotlight, Finder search, the Character
  Viewer) for itself. Control, and Command with Space, still work where the
  system leaves them free.
- **The main keyboard's + - * select on macOS.** 7zFM selects and deselects by
  mask, and inverts the selection, with the numpad's + - and * (Grey keys);
  most Mac keyboards have no numpad, so on macOS the main keyboard's + - and *
  do the same, in the list (in the path box they are text). Shift with the
  numpad's + and - is Select All and Deselect All, as in 7zFM, and without a
  numpad Shift+Command+A is Deselect All, beside Command+A's Select All
  (7zFM's Ctrl+A); 7zFM's Ctrl+Shift+A selects all.
- **Rename, Create Folder and Create File take names inside the folder.** As
  in 7zFM, a name may make folders below the panel's folder ("a/b/c") or move
  an item into a folder beside it ("sub/name"); an absolute path, which
  7zFM's Create Folder and Create File also take, and a name with a ".."
  part, which 7zFM hands to the system on disk, and so to the folder above,
  and stores as it is in an archive, are refused as invalid names, on disk and
  in an archive; so is a typed name holding a '\', which 7zFM takes as a
  folder separator (an item that already has one in its name keeps it).
- **A rename in an archive never gives two items one name.** 7zFM renames an
  archive's item to a name another item there already has, leaving two items
  of that name; 7zpfm refuses it, as a rename on disk does.
- **The macOS File menu lists more commands.** It follows 7zFM's File menu,
  and also lists what 7zFM offers only as a key or a toolbar button: Copy to
  Same… (Shift+F5) after Copy To, Move to Same… (Shift+F6) after Move To,
  Permanently Delete (Shift+Delete) after Delete, and Add to Archive…,
  Extract… and Close Window (Command+W, 7zFM's Ctrl+W) at its end, where 7zFM
  has Exit, which macOS keeps in the application menu as Quit. Closing the
  window ends 7zpfm, as Exit does. The panel's context menu, which takes the
  File menu's commands without Exit as 7zFM's does, lists Copy to Same…,
  Move to Same… and Permanently Delete after their commands, and leaves out
  Add to Archive…, Extract… and Close Window, which stand where Exit is.
- **The Edit menu has one column on Linux.** 7zFM's Edit menu starts a
  second column at Select by Type, with Deselect by Type below it; Qt and GTK
  menus cannot break into columns, so on Linux both follow Deselect... in the
  one column, after a separator.
- **The Edit menu is named Selection on macOS.** On macOS 7zFM's Edit menu
  commands, Select All to Deselect by Type, are in a menu named Selection,
  where Select by Type and Deselect by Type follow Deselect… with no
  separator: a macOS application's Edit menu holds the system's text
  commands (Cut, Copy, Paste, Select All), which the path box and other text
  fields use, and its menus cannot break into columns.
- **Large toolbar buttons are square.** With Large Buttons the toolbar icons
  are 48 pixels square, as the small ones are 24; 7zFM's large button images
  are 48 pixels wide and 36 high. 7zpfm's icons are its own drawings, square at
  every size, and would be squashed or cut in 7zFM's shape.
- **Copy puts the files on the clipboard too.** Copy (Ctrl+C or Ctrl+Insert;
  Command+C on macOS) puts the names of the items it copies (the selected
  items, or the focused one when none is selected) on the clipboard as text,
  one per line, and also the items themselves, so that a file manager can
  paste them; items inside an archive are first extracted to a temporary
  folder. 7zFM puts only the selected names there, separated by CR LF. Cut
  (Ctrl+X) and Paste (Ctrl+V or Shift+Insert) move or copy items between
  folders, archives and other applications; in 7zFM they do nothing. On
  macOS, Move Items Here (Command+Option+V) moves what was copied. A Cut is
  pasted once, and items cut, copied or dragged from an archive that has
  changed since its view opened are refused: "Source changed or Cut was
  already consumed. Select the source again." A clipboard another program replaced
  while an archive's items were extracted is kept, and the Copy is said to
  have put nothing there.
- **On Wayland, a symbolic link the Qt downloads copy or drag arrives as what
  it leads to.** Copy and a drag offer a symbolic link on disk by the link's
  own path, as 7zFM's drag does, and over X11 the program that takes it gets
  the link. On a Wayland session the system's Qt also offers the files
  through the desktop's file transfer portal, which follows each link, so a
  program that reads that offer, such as Dolphin, gets a regular copy of
  what the link leads to, under that file's name, as Dolphin's own copies of
  a link do there. This is Qt's behaviour, seen with Qt 6.12.1; Qt's 6.12
  and development sources had not changed it when this was written. The GTK
  download is not affected: it offers its files without the portal.
- **The 7-Zip submenu is offered inside archives.** In an archive, the 7-Zip
  submenu of the context menu and of the File menu offers Extract, Extract
  Here, Extract to, Test and CRC SHA for the selected items, extracting them
  beside the archive. 7zFM offers the submenu only in folders on disk.
- **A 7-Zip entry chosen too late is refused.** 7zFM's 7-Zip context menu
  keeps the paths of the items it opened for and runs on them. 7zpfm runs an
  entry of the 7-Zip submenu on the panel's items, so an entry chosen after
  the panel showed another folder, its selection changed or its archive was
  changed on disk does nothing and says "The folder or the selection changed.
  Open the context menu again." A desktop's request (a file manager's 7-Zip
  menu) whose items 7zpfm cannot all select is refused in the same words. The
  File menu's commands in the context menu run on the panel as it is, as
  7zFM's do.
- **Open archive opens it in the panel.** The 7-Zip submenu's Open archive
  opens the archive in the same panel; 7zFM starts a new window for it, because
  its submenu is the one it adds to Explorer, which has no panel to open it in.
- **Delete Temporary Files lists 7zpfm's own temporary files.** Its list
  has 7zFM's columns, keys and menu, over 7zpfm's store rather than the
  system's temporary folder: the sessions, the exports, mail attachments and
  recovery copies in them, and what they hold, with a seventh column, State.
  7zFM lists its own folders in the system's temporary folder (7zE, 7zO or
  7zS and eight letters or digits) and everything inside them. Delete
  refuses, before asking, a selection that holds the files of a 7zpfm that
  still runs, anything 7zpfm did not make, or an item it cannot trust (a
  link where the store has a folder, another user's, one others can change,
  one on another device, a mount point or one it cannot read), and names the
  first such
  item; mail attachments and recovery copies go only after a second
  confirmation, whose Cancel, the default, deletes nothing chosen. Open
  Outside : 7-Zip opens the item in the panel (a folder shown, a file opened
  as an archive or shown in its folder), where 7zFM starts a new window. A
  store that cannot be listed is said and the list does not open, where 7zFM
  opens it empty. Properties is unavailable with nothing selected, and ".."
  is not listed at the store's own level, where 7zFM shows both doing
  nothing. On macOS the keys are the panels': the delete key goes up,
  forward delete deletes, Option+Return shows Properties, Command+R reads
  the list again and Shift+Command+F3, F5 and F6 sort it.
- **Exports and mail attachments are kept for the program reading them.** The
  files a drag or Copy puts out of an archive, and the archive Compress and
  email hands to the mail program, stay after the drop, after the message is
  composed and after 7zpfm quits, until Delete Temporary Files removes them:
  the program that receives them can read them later than 7zpfm can tell.
  7zFM deletes its drag folder as soon as the drop returns, and its mail
  folder once the mail program's window closes. An attachment that never
  reaches the mail program, after a compression that failed, is removed, as
  7zFM's is.
- **On Linux a mailed archive's name takes '_' for a comma, a backslash, a
  control character or a byte that is not UTF-8.** Compress and email makes
  its archive under the name typed with '_' in place of each of them, whatever
  the mail program, since xdg-email, which hands the archive to it, can change
  them: its way to Thunderbird splits the list of attachments at a comma, and
  its echo turns a backslash and what follows into another character (on that
  way, and where the shell is dash), and it passes UTF-8 only, so the mail
  program would be given a file that does not exist. 7zFM mails the archive
  under the name typed, where no name holds a backslash or a control
  character.

## Dialogs

- **Options leaves out what only Windows has.** The Settings page has no "Show
  system menu", which adds the commands of Windows' own context menu to
  7zFM's. The 7-Zip page has no "(32-bit)" box, a second shell integration for
  Windows' 32-bit programs, and no "Propagate Zone.Id stream" list: on macOS
  the quarantine attribute takes that stream's place and is always carried
  over (see "macOS quarantine"), and Linux has no such mark.
- **Options on macOS leaves out two more boxes.** "Integrate 7-Zip to shell
  context menu" gives way to Register Finder Services and Services Settings,
  since System Settings shows and hides Finder's actions (see "Finder Services
  follow System Settings"). "Use large memory pages" is absent, as 7zpfm does
  not use large pages on macOS.
- **Boxes for what cannot be done are shown disabled.** Add to Archive's
  "Create SFX archive" is disabled: the modules 7-Zip puts in front of such an
  archive are Windows programs, and there is no portable one. Its options
  "Store alternate data streams" and "Store file security", and Extract's
  "Restore file security", are disabled, as Linux and macOS have neither
  Windows' streams nor its security descriptors. On macOS so is "Do not
  change source files last access time" (docs/limitations.md). Each box's tip
  gives the reason.
- **Properties of an item on disk is 7zpfm's own list.** It shows what the
  panel knows of the item, read-only, in the list it shows for an archive's
  items. 7zFM opens Windows' property sheet, where attributes and permissions
  can be changed as well.
- **Dialogs on macOS have no minimize button.** 7zFM's dialogs that can be
  resized, the Benchmark and the progress window among them, can be minimized.
  7zpfm's hold the main window until they close, and one in the Dock would
  leave a window that does not answer and nothing on the screen to say why. On
  Linux the window manager decides which buttons a dialog has.

## The desktop's menus and file types

- **Dolphin's 7-Zip actions are those one label can name.** As 7zFM's
  Explorer menu, Dolphin's 7-Zip actions follow the 7-Zip page (each item of
  its list, Cascaded, Icons). Dolphin gets Open archive, Extract files...,
  Extract Here, Extract to <Folder>, Test archive, Add to archive... and Add
  to <Archive>.7z and .zip, named as the page's list names them, since a
  Dolphin action has one label for every selection; Open archive >, the email
  items and CRC SHA are in 7zpfm's own menus only. With none of those items
  checked Dolphin has no 7-Zip action, and Integrate 7-Zip to shell context
  menu is unchecked when the page opens again.
- **Finder Services follow System Settings.** On macOS 7zpfm's actions in
  Finder are Services: macOS lists them in its Services menu, the user shows
  or hides each in System Settings, and the 7-Zip page's list, Cascaded and
  Icons do not change them. Their titles are the list's (Add to <Archive>.7z,
  Extract to <Folder>), in the language macOS gives 7zpfm (System Settings >
  General > Language & Region), not the Language page's: Finder reads them
  from the app, which cannot change them. macOS's own words in 7zpfm (a text
  field's menu, the open and save panels) follow that language too, as 7zFM's
  Windows dialogs follow Windows'; a language 7zpfm has no catalogue for keeps
  them in English. Register Finder Services acts at once.
- **Dolphin and Finder offer Open, Extract and Test for archive types.**
  7zFM's Explorer menu offers them for any file whose extension is not on its
  list of other kinds of files, and with Shift held for those too. Dolphin and
  Finder offer them for the System page's archive types, and cannot tell that
  Shift is held. 7zpfm's own menus follow 7zFM's rule, Shift included.
- **An association is a file type's.** The System page lists 7zFM's
  extensions, but the desktop associates file types: extensions that share
  one (tbz and tbz2, lzh and lha, wim and swm, and on macOS gz and gzip)
  change together. A row whose extension the system gives another kind of
  file (VHDL source for .vhd on some systems) cannot be changed and says why.
  On Linux, for an extension the system knows no type for, 7zpfm declares a
  type of its own in the user's MIME database while 7zpfm opens it.
- **macOS never leaves a type without an application.** Unticking a type
  gives it back to the application that had it when the page opened; one
  7zpfm already opened then stays (Finder's Get Info chooses another). 7zFM's
  page removes the association. All users is unavailable on both platforms:
  Linux keeps those defaults in files only an administrator can change, and
  macOS has none.
- **The System page shows icons only for 7zpfm's own types.** On Linux a row
  of the System page has 7zpfm's icon where 7zpfm opens the type, and no icon
  otherwise; on macOS no row has an icon. 7zFM shows each type's icon on
  every row.
- **A failed association keeps Options open.** When the System page cannot
  change an association, Options says why below its pages and stays open,
  after OK as after Apply. 7zFM says why in a message box, and its OK then
  closes Options.

## Messages

- **A damaged archive says why it does not open.** When Open or Open Inside
  meets a file 7-Zip knows as an archive but cannot open, 7zpfm names the
  error and the type: "Cannot open …: Headers Error: Cannot open the file as
  [7z] archive". 7zFM's Open Inside says nothing, and its Open hands the file to
  the program associated with its type. A file that is not an archive, or whose
  first bytes no longer say so, is treated as in 7zFM, and so are documents such
  as .xls and .doc: Open hands them to their own program.
- **Many error messages give more detail.** Where 7zFM says only that something
  failed, or says nothing, 7zpfm often names the item, folder or archive and
  gives the reason. For example: a selected folder whose size cannot be
  counted says why, where 7zFM shows it as empty; a folder that cannot be
  watched for Auto Refresh is named, with the reason, and so is the number of
  a Flat View's subfolders left unwatched; a read-only archive gives its reason
  (a read-only format, a read-only parent archive, a parser region) besides
  "Cannot update file … Read-only"; a private folder that cannot be removed
  after extraction is listed ("Cannot remove folder") and counted under
  "Errors"; the folder of an archive's items extracted for a Copy, a drag or
  a drop and then not used is said when it cannot be removed ("Cannot
  remove folder"); running out of memory is reported as out of memory, where 7zFM
  reports some cases as an unspecified, data or headers error or as "not
  implemented", and Properties reports a property it cannot read for lack of
  memory instead of the shorter list 7zFM shows;
  an Add whose format handler leaves an input open fails as an internal
  engine error, where 7zG says "Unspecified error" before "There are
  unclosed input files:" and the inputs;
  a thread that cannot be started is named as such ("Can't create thread"); a
  panel preference that cannot be read (Show grid lines and the others, the
  time format, the list modes, the toolbars) is named in the status line with
  its reason, where 7zFM uses its default silently (a settings file that
  cannot be read at all is said once at startup instead); an item that cannot
  be examined (a folder above it without permission, an I/O error) is not
  taken for one that is not there: Combine Files stops at a part it cannot
  examine, naming it, and combines nothing, where 7zFM ends the list of parts
  there and combines the earlier ones; Split File, Test of a selection on
  disk, a typed path and a copy's destination give the reason, where 7zFM
  says the file cannot be found or leaves the item out; and others.
- **Archive text is cut at 128 KiB.** A property value, message or report
  line that comes from an archive and is longer than 128 KiB is cut there and
  ends with " ...", in the lists, Properties (Copy included), progress windows
  and reports; an item's path that long is refused as "file name too long".
  7zFM passes such text whole and shows what its controls fit; a hostile
  archive could make one line hold hundreds of MiB. The names 7zFM lists never
  come near it (see docs/limitations.md).
- **Why an operation failed is the last row of its window.** When an operation
  stops at a failure, 7zpfm ends its progress window with the reason as the
  last row, numbered with the others, even when a row above already gives it
  with its item; so it does for a failure no row gives. 7zFM shows that reason
  in a message box of its own once the operation ends. As in 7zFM, an
  operation that went on past the items it listed (an Extract or Test of
  damaged items, an Add that left inputs out) and a copy or move between
  folders, which 7zFM ends as a cancel, end with their rows alone.

## Two archive items with one name on disk

An archive can hold the same name twice, and on a case-insensitive volume (the
macOS default) two names that differ only in case or Unicode normalisation are
one name on disk.

- **Extract, and Copy and Move out of an archive** (F5, F6, drag and
  clipboard) ask about the second item, as 7zFM's extraction does; choosing
  Auto Rename keeps both.
- **A move that skips it** keeps every item in the archive and lists the one it
  skipped (7zFM does not move out of archives; see "Moving out of an archive").
- **Copy and Move into another archive** leave the second item out without a
  question and list it; a move then keeps every item in the source archive.
  7zFM asks about it, as about any file in the way of its staged copy.
- **One of two items of the same name.** 7zpfm's operations name archive
  items, not list rows, so it cannot tell two items of one name apart: Copy,
  Extract, Test and hash take every item of the name (of a file and a folder
  of one name, the second written then fails and is listed), and Rename,
  Comment, Delete, Move, Open Inside, View, Edit, Open Outside and Diff of one
  of them are refused, in upstream's words for such an archive ("Duplicate
  filename in archive"). 7zFM acts on the row's item.
