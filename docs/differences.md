# Differences from 7-Zip File Manager

7zpfm follows 7-Zip File Manager (7zFM) closely, including how it reports and
recovers from errors. Where it behaves differently on purpose, this page says
how, in a sentence or two. Each item links to the section of
[DIVERGENCES.md](../DIVERGENCES.md) that holds its full entry, under the same
title, with the details and the reasons.

Features of 7zFM that have no counterpart on Linux or macOS, or that 7zpfm does
not offer yet, are listed in [limitations.md](limitations.md).

## Safety

- [Absolute pathnames asks before it writes outside the
  destination](../DIVERGENCES.md#safety): when that Path mode of Extract would
  write outside the folder you chose, 7zpfm first says how many files and where.
  Full pathnames, the default, stays inside the folder, as in 7zFM.
- [Absolute pathnames is not remembered](../DIVERGENCES.md#safety): each Extract
  starts without it.
- [Absolute pathnames never follows an archive's own
  link](../DIVERGENCES.md#safety): only links that were there before the
  extraction are followed.
- [Permissions](../DIVERGENCES.md#safety): extracted files keep only their read,
  write and execute permissions; set-user-ID, set-group-ID and sticky bits are
  dropped.
- [macOS quarantine](../DIVERGENCES.md#safety): on macOS, everything extracted
  from a quarantined archive is quarantined too, so the system's own checks still
  apply. A file whose quarantine cannot be read is not extracted or copied.
- [Opening files from archives](../DIVERGENCES.md#safety): 7zpfm asks before it
  hands an executable or a script to the system. It refuses to hand on a name
  disguised with direction-control characters or padding, or one that is not
  valid UTF-8.
- [Split and Combine read only regular files](../DIVERGENCES.md#safety): a
  symbolic link chosen for Split, or found among Combine's parts, is refused;
  7zFM follows it.
- [Hashing special files and link loops](../DIVERGENCES.md#safety): a hash
  leaves out pipes, devices and links that lead back into their own folders, and
  lists each as an error, where 7zFM could wait or loop without end.
- [Archives open from regular files](../DIVERGENCES.md#safety): only a regular
  file opens as an archive. A device or a pipe does not, where 7zFM can open a
  whole disk as an archive.
- [A FIFO or device is never read as a file](../DIVERGENCES.md#safety): a pipe or
  device named in a checksum file, or put in the place of a file during an
  operation, is reported, not read, so nothing waits on it.
- [Special files are left out of Add and copies](../DIVERGENCES.md#safety):
  pipes, devices and sockets are listed and skipped when you add to an archive,
  copy or move; the rest goes on.

## Running out of memory

- [An operation that runs out of memory stops and says so](../DIVERGENCES.md#running-out-of-memory):
  testing or extracting several archives stops there, where 7zFM goes on to the
  next archive.
- [An archive whose payload cannot be opened for lack of memory is not shown as its outer archive](../DIVERGENCES.md#running-out-of-memory):
  7zpfm says it ran out of memory instead of showing the outer wrapper (of an
  .rpm, for example) as 7zFM does.
- [An operation whose progress window cannot be made runs nothing](../DIVERGENCES.md#running-out-of-memory):
  if memory runs out before the progress window opens, the operation does not
  start and 7zpfm says why. 7zFM runs it without a window, Cancel or questions.

## Starting

- [On macOS, 7zpfm stays open when the path it was opened with does not open](../DIVERGENCES.md#starting):
  it says why and shows the folder that holds the file, as Mac applications do.
  7zFM, and 7zpfm on Linux, say why and exit.
- [On macOS, an option 7zpfm does not know is passed over with the argument after it](../DIVERGENCES.md#starting):
  macOS reads `-Name value` on the command line as a setting for the program, so
  7zpfm leaves such pairs to the system and a mistyped option is ignored. On
  Linux an unknown option is refused.
- [A saved folder that does not open is said and replaced](../DIVERGENCES.md#starting):
  a panel's saved folder opens as far as it can. If it still cannot open, 7zpfm
  says so and shows Volumes, where 7zFM exits.
- [A corrupted settings file is named](../DIVERGENCES.md#starting): 7zpfm keeps
  every setting it can read and names the damaged file once at startup. It never
  overwrites a settings file it cannot read at all, or one another version wrote.
- [On Wayland, and in the GTK window, the window opens where the system puts it](../DIVERGENCES.md#starting):
  the window's size, maximized state and panels are restored, but Wayland and
  GTK 4 do not let a program choose where its window goes.
- [Settings that cannot be saved are said at startup](../DIVERGENCES.md#starting):
  when the settings folder cannot be written, 7zpfm says so as it starts, since
  every change would be lost.

## Extraction

- [Questions come after the archive is read](../DIVERGENCES.md#extraction):
  7zpfm extracts into a private folder inside the destination and then moves the
  files into place, so questions about existing files come after the archive is
  read, not item by item.
- [Cancelling](../DIVERGENCES.md#extraction): what was extracted before a cancel
  is kept, as in 7zFM, but nothing more is asked and nothing that would replace
  an existing file is moved into place.
- [A file whose writing fails part way is not kept](../DIVERGENCES.md#extraction):
  when a file cannot be written whole (a full disk, a file too large for its
  filesystem), it is listed and left out, and an existing file of its name stays
  as it was. 7zFM deletes the existing file and keeps the partial one.
- [Modes and times that cannot be set are listed](../DIVERGENCES.md#extraction):
  on a filesystem that cannot keep them (FAT, some network mounts), the data is
  still written, and each item whose permissions or times could not be set is
  listed as an error.
- [A link where Extract makes a folder of its own](../DIVERGENCES.md#extraction):
  a folder that Extract creates for an archive (Extract to "name/") is never
  reached through a symbolic link already in its place. Folders you choose are
  followed through their links, as in 7zFM.
- [A relative folder in the Extract dialog](../DIVERGENCES.md#extraction): a
  relative folder typed in the Extract, Split or Combine dialog is taken from the
  folder the dialog proposed, not from a working folder you cannot see.
- [Hard links across a mount point become copies](../DIVERGENCES.md#extraction):
  names of one file extracted on both sides of a mount point each get their own
  copy of the data, where 7zFM fails to make the link.

## Adding to an archive

- [An empty archive name is refused](../DIVERGENCES.md#adding-to-an-archive): an
  empty name, or one that ends with "/", is an incorrect archive path. 7zFM makes
  a file named ".7z".
- [Files are compared before they are deleted](../DIVERGENCES.md#adding-to-an-archive):
  with "Delete files after compression", 7zpfm checks every file against the new
  archive before it deletes any source. If anything differs, or there is no room
  to check, every source is kept.
- [Synchronize asks before it removes items](../DIVERGENCES.md#adding-to-an-archive):
  Synchronize removes the archive's items that are not among what you add, so
  7zpfm asks first. 7zFM goes ahead.
- [An archive named by a link is not updated](../DIVERGENCES.md#adding-to-an-archive):
  when the archive's name is a symbolic link or another special file, nothing is
  changed. 7zFM replaces the link with the new archive and leaves the one it led
  to as it was.
- [An archive is not made inside what it adds](../DIVERGENCES.md#adding-to-an-archive):
  an archive that would lie inside a selected folder, or be one of the selected
  files, is refused.
- [A working folder inside what is added is not used](../DIVERGENCES.md#adding-to-an-archive):
  when the working folder lies inside what is added, the temporary archive is
  made beside the archive instead, so it is never added to itself.
- [Nothing left to add makes no archive](../DIVERGENCES.md#adding-to-an-archive):
  when every input is left out (gone or unreadable), nothing is written. 7zFM
  makes an empty archive.
- [A file that changes while it is added is listed](../DIVERGENCES.md#adding-to-an-archive):
  it is archived as it was read, which may be part old and part new, so it is
  listed, and "Delete files after compression" then deletes nothing. 7zFM says
  nothing.
- [An access time that cannot be kept is listed](../DIVERGENCES.md#adding-to-an-archive):
  with "Do not change source files last access time", a file that cannot be read
  that way is still compressed, and listed with the reason.
- [A link back into its own folder is left out](../DIVERGENCES.md#adding-to-an-archive):
  links are followed as in 7zFM, but one that leads back into a folder it is in
  is listed and left out, instead of being stored again at every level.
- [A followed link is deleted, never what it leads to](../DIVERGENCES.md#adding-to-an-archive):
  when "Delete files after compression" or a move into an archive deletes a
  source reached through a link, it deletes the link, not the files behind it.
- [Creation time is the birth time](../DIVERGENCES.md#adding-to-an-archive):
  "Store creation time" stores when each file was created. Where the system has
  no creation time, the file's change time is stored and the file is listed.
- [In the GTK window, Browse asks before it names an existing archive](../DIVERGENCES.md#adding-to-an-archive):
  GTK's save dialog always asks before it chooses an existing file, and cannot be
  told not to.
- [In the GTK window, Browse offers no format's filter](../DIVERGENCES.md#adding-to-an-archive):
  GTK's file dialog cannot say which filter was chosen, so it offers all archives
  and all files, and the format follows the name's extension.
- [Parameters hold at most 4096 bytes](../DIVERGENCES.md#adding-to-an-archive):
  the Parameters text is saved with the settings, so longer text is refused.
- [Compress shared files is checked and disabled on Linux](../DIVERGENCES.md#adding-to-an-archive):
  Linux always lets one program read a file another is writing, so there is
  nothing to choose.

## Changing an archive

- [A change that cannot fit stops before writing](../DIVERGENCES.md#changing-an-archive):
  before it rewrites an archive, 7zpfm checks that there is room and stops if
  there is not. 7zFM finds out when the disk fills.
- [A cancelled change is not listed again](../DIVERGENCES.md#changing-an-archive):
  after a cancelled Rename, Create Folder, Create File or Comment in an archive,
  the panel stays as it was, since nothing changed.
- [An archive with data after its end offers no changes](../DIVERGENCES.md#changing-an-archive):
  such an archive cannot be changed, as in 7zFM, so its changing commands are
  disabled instead of offered and then failed.
- [Create File is disabled in an archive](../DIVERGENCES.md#changing-an-archive):
  neither program can make a file in an archive; 7zFM offers the command, asks
  for a name and then fails.
- [A folder is not made where an item is](../DIVERGENCES.md#changing-an-archive):
  Create Folder in an archive refuses a name a file already has, and a path below
  a file.
- [A WIM holding a path its handler cannot give is not changed](../DIVERGENCES.md#changing-an-archive):
  a WIM archive with extremely deep or long paths can be read but not changed,
  because writing it would lose those items' folders.

## Comments

- [The comment file is replaced, not written in place](../DIVERGENCES.md#comments):
  comments on files on disk are kept in the folder's descript.ion file as in
  7zFM, but the file is written anew and then put in place. 7zpfm refuses to
  write over one it cannot read safely, so comments other programs stored there
  are not lost.

## Links

- [A file or folder is not turned into a link](../DIVERGENCES.md#links): Link
  changes or removes an existing symbolic link, but does not turn a file or
  folder into one.
- [A hard link's relative target](../DIVERGENCES.md#links): a relative target
  for a hard link is taken from the link's folder, as for a symbolic link.
- [Link lists the panel again](../DIVERGENCES.md#links): after Link, the panel
  is listed again, so the new link shows at once.

## Splitting and combining

- [Output that cannot fit is refused first](../DIVERGENCES.md#splitting-and-combining):
  Split and Combine check for free space before they write anything.
- [An incomplete file is removed](../DIVERGENCES.md#splitting-and-combining):
  when Split or Combine stops on a failure or a cancel, the unfinished file is
  deleted; completed volumes stay.
- [The panel is listed again](../DIVERGENCES.md#splitting-and-combining): after
  Split or Combine, the panel is listed again, so the new files show at once.

## Hashing

- [A damaged archive member is left out of the sums](../DIVERGENCES.md#hashing):
  a member that fails its check is listed as an error and not added to the
  totals.
- [Each file's sum is listed too](../DIVERGENCES.md#hashing): after a hash of a
  folder or of several files, the results also list each file's own checksum.

## Folder sizes

- [Running out of open files or memory stops the count](../DIVERGENCES.md#folder-sizes):
  7zpfm stops and says so, instead of counting what it could not read as empty.
- [View (F3) shows its progress and can be cancelled](../DIVERGENCES.md#folder-sizes):
  a slow count of folder sizes shows a window with Cancel. A folder that cannot
  be counted is named, and links to folders are not followed.

## Auto Refresh

- [An open archive is refreshed too](../DIVERGENCES.md#auto-refresh): with Auto
  Refresh on, an open archive is listed again when its file changes.
- [Flat View is refreshed by its subfolders too](../DIVERGENCES.md#auto-refresh):
  7zpfm also watches the subfolders a Flat View lists and the folders expanded in
  Tree view; on Linux, up to 1,000 of them.
- [A change is shown sooner, and a slow refresh is not repeated at once](../DIVERGENCES.md#auto-refresh):
  a change shows after 0.18 seconds instead of up to a second, and a folder that
  is slow to list is not listed again back to back.
- [A refresh that fails keeps the list](../DIVERGENCES.md#auto-refresh): when a
  folder cannot be listed again, the panel keeps its rows and says they are out
  of date, where 7zFM empties the list.
- [An archive changed since it was listed takes no command](../DIVERGENCES.md#auto-refresh):
  when another program changes an open archive's file, its commands other than
  Properties are disabled until it is listed again.
- [A folder that has gone is shown empty, and watched](../DIVERGENCES.md#auto-refresh):
  when the folder shown is deleted, the panel says so, and lists it again if it
  comes back.
- [Auto Refresh is kept](../DIVERGENCES.md#auto-refresh): turned off, it stays
  off at the next start, as the list modes and toolbars stay as you set them.

## Moving and deleting

- [Typed archive destinations](../DIVERGENCES.md#moving-and-deleting): in the
  Copy and Move dialog you can type the path of an archive, or of a folder inside
  one, to copy or move items into it.
- [Copy to Same and Move to Same act on items on disk](../DIVERGENCES.md#moving-and-deleting):
  inside an archive, Shift+F5 and Shift+F6 say at once that the operation is not
  supported. 7zFM opens its dialog first and then fails.
- [A copy or move into one of its own folders does nothing](../DIVERGENCES.md#moving-and-deleting):
  a selected folder, or a folder inside one, typed as the destination is refused
  before anything is copied.
- [The dialogs' lists keep fewer long paths](../DIVERGENCES.md#moving-and-deleting):
  the lists of earlier destinations, and Folders History, leave out paths longer
  than 4096 bytes, and each list is limited in total size.
- [A copy goes on past an item that has gone](../DIVERGENCES.md#moving-and-deleting):
  when a chosen item has gone since the panel listed it, Copy To and Move To list
  it and copy the rest.
- [A move that copies and left anything out deletes nothing](../DIVERGENCES.md#moving-and-deleting):
  when a move to another disk or out of an archive skips or fails any item,
  every source is kept and the reasons are listed.
- [Replacing a file](../DIVERGENCES.md#moving-and-deleting): a replacement is
  written beside the existing file and then takes its place, so a copy that fails
  leaves the old file as it was.
- [The replace question shows one icon for every item](../DIVERGENCES.md#moving-and-deleting):
  the question before replacing an item shows one generic icon, because 7zpfm
  does not read files to find their icons.
- [Moving out of an archive](../DIVERGENCES.md#moving-and-deleting): Move (F6),
  or Cut and Paste, out of an archive extracts the items and then deletes them
  from the archive, after asking. 7zFM does not offer it.
- [Delete asks before the Trash](../DIVERGENCES.md#moving-and-deleting): Delete
  asks before it moves items to the Trash. When a delete is permanent
  (Shift+Delete, or in an archive), No is the default answer.
- [Delete to the Trash runs in 7zpfm's progress window](../DIVERGENCES.md#moving-and-deleting):
  the items go to the Trash one at a time in 7zpfm's progress window, with Pause
  and Cancel. 7zFM leaves the move to the system.
- [Delete can delete permanently](../DIVERGENCES.md#moving-and-deleting): with
  "Move deleted files to Trash" off in Options, Delete deletes permanently.
- [A permanent Delete keeps mount points](../DIVERGENCES.md#moving-and-deleting):
  a permanent delete never goes into a volume mounted inside the folder it
  deletes.
- [The panel an operation wrote into is listed again](../DIVERGENCES.md#moving-and-deleting):
  after a paste, a drop, Add to Archive, Extract and similar commands, the panel
  that received the files is listed again, so they show at once.
- [Flat View's delete question does not name a folder's contents](../DIVERGENCES.md#moving-and-deleting):
  in an archive's Flat View a folder's row is deleted alone, as in 7zFM, whose
  question speaks of all its contents too.

## Archives inside archives

An archive opened inside another archive is a private copy, as in 7zFM: leaving
it asks whether to write your changes into the enclosing archive.

- [Yes and No only](../DIVERGENCES.md#archives-inside-archives): that question
  offers Yes and No. 7zFM also offers Cancel, which does what No does.
- [A move that does not open keeps the levels](../DIVERGENCES.md#archives-inside-archives):
  when a move's destination cannot be opened, the panel stays in the inner
  archive with its changes.
- [Typed destinations](../DIVERGENCES.md#archives-inside-archives): a copy into
  an inner archive by its typed path writes the change up through every enclosing
  archive when the copy ends.
- [Properties name the archive by its path](../DIVERGENCES.md#archives-inside-archives):
  an inner archive's Properties name it by its path in the enclosing archive,
  not by a temporary copy's name.

## Editing files from archives

- [You say when you have finished with the file](../DIVERGENCES.md#editing-files-from-archives):
  after View, Edit, Open Outside or Diff of a file in an archive, 7zpfm asks you
  to confirm that you have closed it, because on Linux and macOS a program's end
  does not mean the file is closed.
- [A failed update is not listed again](../DIVERGENCES.md#editing-files-from-archives):
  when an edited file cannot be written back, the archive and the panel stay as
  they were, and the edited copy is kept.
- [Diff also compares files inside archives](../DIVERGENCES.md#editing-files-from-archives):
  Diff works inside archives, by extracting the two files to a temporary folder.
  7zFM's Diff works only on disk.

## Passwords

- [A remembered password that fails is asked about once](../DIVERGENCES.md#passwords):
  when the password an open archive keeps does not fit another file in it, 7zpfm
  asks for that file's password. 7zFM only reports the failure.
- [The other panel shares an archive's password](../DIVERGENCES.md#passwords):
  when the other panel shows a folder of the same open archive, it does not ask
  for the password again, since this panel already holds it.
- [Opening an archive with a wrong password launches nothing](../DIVERGENCES.md#passwords):
  when the password you type on Open is wrong, 7zpfm says so and stops, instead
  of handing the file to another program.

## Language

- [Every message is in your language](../DIVERGENCES.md#language): messages that
  7zFM always shows in English, such as extraction errors, are translated too.
- [The Language page offers "Automatic (system locale)"](../DIVERGENCES.md#language):
  after choosing a language you can go back to following the system's.
- [The Language page counts messages](../DIVERGENCES.md#language): it reports a
  catalogue's missing and extra messages by their text, not by line numbers of a
  language file.
- [A language that cannot be loaded is said at startup](../DIVERGENCES.md#language):
  when the catalogue of the language 7zpfm starts in cannot be read, it says so
  at each start until it can.
- [In the GTK window, GTK's own words follow the system's language](../DIVERGENCES.md#language):
  GTK's file chooser and other GTK texts follow the system's language, not the
  Language page.
- [In the Qt window, Qt's own words come from the system's Qt](../DIVERGENCES.md#language):
  Qt's own texts follow the Language page only where the system has Qt's
  translation for that language.
- [A right-to-left language lays the windows out right to left](../DIVERGENCES.md#language):
  in Arabic every window and dialog is mirrored, while paths, names, sizes and
  dates keep their order. 7zFM turns only its texts.

## The panels

- [Show real file icons is on until it is turned off](../DIVERGENCES.md#the-panels):
  it starts on, because turned off it shows one icon for all files and one for
  all folders.
- [The time format is kept](../DIVERGENCES.md#the-panels): the View menu's time
  precision and UTC choice are kept for the next start, as its list modes and
  toolbars are.
- [The status line shows the free space](../DIVERGENCES.md#the-panels): each
  panel shows the free and total space of the volume that holds its folder.
- [Volumes show every volume's details](../DIVERGENCES.md#the-panels): Volumes
  lists each mounted volume with its sizes, type, label and file system,
  removable ones included; network volumes show only their type and file system.
- [Volumes offer no 7-Zip entries, copies or changes](../DIVERGENCES.md#the-panels):
  commands that would write into a volume's root, or read every mounted
  filesystem, are disabled for a volume.
- [A drop of temporary files proposes the home folder](../DIVERGENCES.md#the-panels):
  when dropped files come from the temporary folder, Add to Archive proposes your
  home folder.
- [Archive items dragged from another program](../DIVERGENCES.md#the-panels): on
  Linux, items dragged from another archive program (KDE's Ark, for example) are
  extracted where they are dropped. On macOS, another 7zpfm window's archive
  items are refused.
- [A right-button drag from another program shows no menu](../DIVERGENCES.md#the-panels):
  another program's drag does not say which mouse button made it, so the drop
  menu appears only for drags started in 7zpfm.
- [Tree view](../DIVERGENCES.md#the-panels): a fifth view, after Details, in
  which folders expand in place, so items from several levels can be selected
  for one command.
- [Flat View's listing can be cancelled](../DIVERGENCES.md#the-panels): a Flat
  View that is slow to list shows a window with Cancel.

## Commands and keys

- [Help is a built-in guide](../DIVERGENCES.md#commands-and-keys): F1 and each
  dialog's Help show guidance built into 7zpfm, which works offline.
- [About calls the x64 architecture x86_64](../DIVERGENCES.md#commands-and-keys):
  the About box names the processor architecture as Linux and macOS do.
- [A configured program's arguments are split here](../DIVERGENCES.md#commands-and-keys):
  the programs set for View, Editor and Diff run without a shell. Their arguments
  are split at spaces, and double quotes group them.
- [On Wayland, the Qt pre-6.11 download gives a program no token](../DIVERGENCES.md#commands-and-keys):
  with that download on Wayland, a program started for View, Edit, Diff or Open
  may stay behind other windows, because Qt 6.2.4 cannot ask for the token that
  brings it forward.
- [A change's key that cannot run says why](../DIVERGENCES.md#commands-and-keys):
  the key of a change that cannot run names the operation and the reason.
- [Name and comment boxes have no list](../DIVERGENCES.md#commands-and-keys):
  Create Folder, Create File and Comment take one line of text, without 7zFM's
  drop-down list, which is always empty.
- [7zFM's version-control commands are absent](../DIVERGENCES.md#commands-and-keys):
  7zFM's hidden Ver Edit, Ver Commit, Ver Revert and Ver Diff commands rely on
  Windows features, and 7zpfm has none of them.
- [Ctrl+L takes the path box](../DIVERGENCES.md#commands-and-keys): Ctrl+L
  (Command+L on macOS) moves to the current panel's path box, since desktops
  often keep 7zFM's Alt+F1 and Alt+F2 for themselves.
- [View keys use Command on macOS](../DIVERGENCES.md#commands-and-keys): the
  view and sort keys use Command on macOS (Command+1 to Command+5, and
  Shift+Command+F3 to F7), because macOS keeps the Control keys for itself.
- [Command+Y is View on macOS too](../DIVERGENCES.md#commands-and-keys): a
  Mac's F3 is Mission Control unless Fn is held, so View also takes Command+Y.
- [List keys use Option+Command on macOS](../DIVERGENCES.md#commands-and-keys):
  7zFM's Ctrl with the arrow keys, and Ctrl+Space, are Option+Command with the
  arrow keys, and Option+Space, on macOS.
- [The main keyboard's + - * select on macOS](../DIVERGENCES.md#commands-and-keys):
  most Mac keyboards have no numeric keypad, so the main keyboard's + - and *
  select, deselect and invert the selection.
- [Rename, Create Folder and Create File take names inside the folder](../DIVERGENCES.md#commands-and-keys):
  a typed name that is an absolute path, or holds a ".." part or a backslash, is
  refused.
- [A rename in an archive never gives two items one name](../DIVERGENCES.md#commands-and-keys):
  renaming an item in an archive to a name another item there has is refused.
- [The macOS File menu lists more commands](../DIVERGENCES.md#commands-and-keys):
  it also lists commands 7zFM offers only as a key or a toolbar button, such as
  Copy to Same, Move to Same and Permanently Delete.
- [The Edit menu has one column on Linux](../DIVERGENCES.md#commands-and-keys):
  Qt and GTK menus cannot split into two columns as 7zFM's Edit menu does.
- [The Edit menu is named Selection on macOS](../DIVERGENCES.md#commands-and-keys):
  7zFM's Edit menu commands are in a menu named Selection, in one column, since a
  macOS Edit menu holds the system's Cut, Copy and Paste.
- [Large toolbar buttons are square](../DIVERGENCES.md#commands-and-keys): large
  toolbar buttons are 48 by 48 pixels, the shape of 7zpfm's own icons.
- [Copy puts the files on the clipboard too](../DIVERGENCES.md#commands-and-keys):
  Copy puts both the names and the items themselves on the clipboard, so other
  file managers can paste them; Cut and Paste also work, where in 7zFM they do
  nothing.
- [On Wayland, a symbolic link the Qt downloads copy or drag arrives as what it leads to](../DIVERGENCES.md#commands-and-keys):
  with Qt 6.12.1 on Wayland, a program such as Dolphin gets a regular copy of
  the file the link leads to, as its own copies do; over X11 it gets the link.
- [The 7-Zip submenu is offered inside archives](../DIVERGENCES.md#commands-and-keys):
  its Extract, Test and checksum entries are offered for items inside an archive
  too.
- [A 7-Zip entry chosen too late is refused](../DIVERGENCES.md#commands-and-keys):
  when the panel changed after the context menu opened, its 7-Zip entries ask you
  to open the menu again, instead of acting on the old selection.
- [Open archive opens it in the panel](../DIVERGENCES.md#commands-and-keys): the
  7-Zip submenu's Open archive opens it in the same panel. 7zFM starts a new
  window, as it must from Explorer.
- [Delete Temporary Files lists 7zpfm's own temporary files](../DIVERGENCES.md#commands-and-keys):
  it lists 7zpfm's own temporary files, with a State column, and refuses to delete
  anything still in use or not made by 7zpfm.
- [Exports and mail attachments are kept for the program reading them](../DIVERGENCES.md#commands-and-keys):
  files dragged or copied out of an archive, and archives handed to a mail
  program, are kept until Delete Temporary Files removes them, because 7zpfm
  cannot tell when the other program has read them.
- [On Linux a mailed archive's name takes '_' for a comma, a backslash, a control character or a byte that is not UTF-8](../DIVERGENCES.md#commands-and-keys):
  those characters are replaced because the tool that hands the archive to the
  mail program would change them.

## Dialogs

- [Options leaves out what only Windows has](../DIVERGENCES.md#dialogs): there
  is no "Show system menu", no "(32-bit)" shell box and no "Propagate Zone.Id
  stream" list. On macOS the quarantine attribute is always carried over instead.
- [Options on macOS leaves out two more boxes](../DIVERGENCES.md#dialogs):
  Finder Services buttons take the place of the shell context menu's box, and
  there is no "Use large memory pages".
- [Boxes for what cannot be done are shown disabled](../DIVERGENCES.md#dialogs):
  "Create SFX archive", "Store alternate data streams", "Store file security" and
  "Restore file security" are greyed out, with the reason in a tip.
- [Properties of an item on disk is 7zpfm's own list](../DIVERGENCES.md#dialogs):
  it is read-only. 7zFM opens Windows' property sheet, which can also change
  attributes and permissions.
- [Dialogs on macOS have no minimize button](../DIVERGENCES.md#dialogs): they hold
  the main window until they close, so one in the Dock would leave a window that
  does not answer.

## The desktop's menus and file types

- [Dolphin's 7-Zip actions are those one label can name](../DIVERGENCES.md#the-desktops-menus-and-file-types):
  Dolphin's menu gets the 7-Zip actions that can have one fixed label; the others
  are in 7zpfm's own menus.
- [Finder Services follow System Settings](../DIVERGENCES.md#the-desktops-menus-and-file-types):
  on macOS, 7zpfm's actions in the Finder are Services, shown or hidden in System
  Settings and named in the system's language.
- [Dolphin and Finder offer Open, Extract and Test for archive types](../DIVERGENCES.md#the-desktops-menus-and-file-types):
  the desktop's menus offer them for the archive types on the System page, and
  cannot tell whether Shift is held.
- [An association is a file type's](../DIVERGENCES.md#the-desktops-menus-and-file-types):
  extensions that share a file type change together, and an extension the system
  gives another kind of file cannot be changed.
- [macOS never leaves a type without an application](../DIVERGENCES.md#the-desktops-menus-and-file-types):
  on macOS, unticking a type gives it back to the application that had it.
  7zFM removes the association.
- [The System page shows icons only for 7zpfm's own types](../DIVERGENCES.md#the-desktops-menus-and-file-types):
  on Linux only the types 7zpfm opens show an icon; on macOS no row has one.
- [A failed association keeps Options open](../DIVERGENCES.md#the-desktops-menus-and-file-types):
  when an association cannot be changed, Options says why and stays open.

## Messages

- [Many error messages give more detail](../DIVERGENCES.md#messages): where 7zFM
  says only that something failed, 7zpfm often names the item and gives the
  reason.
- [Archive text is cut at 128 KiB](../DIVERGENCES.md#messages): text from an
  archive longer than 128 KiB is cut and ends with "...", so a hostile archive
  cannot flood the window.
- [Why an operation failed is the last row of its window](../DIVERGENCES.md#messages):
  an operation that stops on a failure gives the reason as the last row of its
  progress window, instead of in a separate message box.

## Two archive items with one name on disk

An archive can hold the same name twice. On a volume that ignores case (the macOS
default), two names that differ only in case, or in how an accented letter is
encoded, are also one name on disk.

- [Extract, and Copy and Move out of an archive](../DIVERGENCES.md#two-archive-items-with-one-name-on-disk):
  the second item asks the replace question, as 7zFM's extraction does; Auto
  Rename keeps both.
- [A move that skips it](../DIVERGENCES.md#two-archive-items-with-one-name-on-disk):
  keeps every item in the archive and lists the one it skipped.
- [Copy and Move into another archive](../DIVERGENCES.md#two-archive-items-with-one-name-on-disk):
  leave the second item out without a question, and list it. 7zFM asks.
- [One of two items of the same name](../DIVERGENCES.md#two-archive-items-with-one-name-on-disk):
  commands that act on one item, such as Rename or Delete, are refused for such
  a name; Copy, Extract, Test and hashing take both items.
