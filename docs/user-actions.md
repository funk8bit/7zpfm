# User actions

Everything a user can do in 7zpfm, grouped by where they find it, then what
7zpfm does whatever the user does. Every entry is in all three clients (macOS,
Qt for KDE, and GTK) with its logic in the shared core, unless its notes say
otherwise. Keys are the Linux ones; macOS maps them to Command, Option or
Control, and its menus show each one. Deliberate differences from 7-Zip's File
Manager are in [DIVERGENCES.md](../DIVERGENCES.md); what is missing is in
[limitations.md](limitations.md).

IDs starting `FM.` are 7-Zip File Manager's own features; `ZPF.` are 7zpfm's.

## File menu

| ID | Action | Notes |
|---|---|---|
| FM.FILE.OPEN | Open (Enter) | Folders and archives open in the panel; other files with the desktop's opener. |
| FM.FILE.OPEN_INSIDE | Open Inside (Ctrl+PgDn) | Opens the file as an archive. |
| FM.FILE.OPEN_INSIDE_ONE | Open Inside * | Opens it as any archive type 7-Zip recognises. |
| FM.FILE.OPEN_INSIDE_PARSER | Open Inside # | Opens it with the parser, which finds archives embedded in the file. |
| FM.FILE.OPEN_OUTSIDE | Open Outside (Shift+Enter) | Hands the file to the system; an archive member is extracted to a temporary copy first. On ".." it hands over the folder above. |
| FM.FILE.VIEW | View (F3; on macOS also Command+Y) | A file opens in the configured viewer, an archive member from a temporary copy. On folders, counts their sizes. |
| FM.FILE.EDIT | Edit (F4) | Opens a copy in the editor; when an archive member's copy changes, asks and writes it back into the archive. |
| ZPF.EDIT.CONFIRM_DONE | Finished using the file | The user says when they have finished with an edited copy, before it is checked; a program that ran 2 seconds or more counts as finished. |
| FM.FILE.RENAME | Rename (F2, or a second slow click on the name) | In the list: Enter or leaving the name renames, Escape keeps it. Inside an archive, never gives two items one name. |
| FM.FILE.COPY_TO | Copy To (F5) | |
| FM.FILE.MOVE_TO | Move To (F6) | |
| FM.FILE.DELETE | Delete (Del) | On disk, to the Trash after asking; inside an archive, removes the items. Shift held deletes permanently. |
| FM.FILE.DELETE_PERMANENT | Permanent delete (Shift+Del) | Asks first. Also what Delete does when Options turns the Trash off. Mount points are kept. |
| FM.FILE.SPLIT | Split File | Output that cannot fit is refused before writing; an incomplete part is removed. |
| FM.FILE.COMBINE | Combine Files | As Split File. |
| FM.FILE.PROPERTIES | Properties (Alt+Enter) | A nested archive is named by its path in the outer one. |
| FM.FILE.COMMENT | Comment (Ctrl+Z) | On disk, the folder's `descript.ion` file; in a ZIP archive, the item's comment. Disabled where it cannot succeed. |
| FM.FILE.HASH | CRC submenu | CRC-32 to BLAKE2sp, and * for all of them. |
| FM.FILE.DIFF | Diff | Hidden until a Diff program is set in Options. |
| ZPF.DIFF.IN_ARCHIVE | Diff inside archives | Archive members are compared from temporary copies; nothing is written back. |
| FM.FILE.CREATE_FOLDER | Create Folder (F7) | |
| FM.FILE.CREATE_FILE | Create File (Ctrl+N, Shift+F4) | Disabled inside an archive. |
| FM.FILE.LINK | Link | Hard and symbolic links. |
| FM.FILE.EXIT | Exit (Alt+F4, Ctrl+W) | No core part. On macOS, Quit and Close Window; closing the last window quits. |

## Edit menu (Selection on macOS)

On macOS, + - * on the main keyboard select as the numeric keypad's do.

| ID | Action | Notes |
|---|---|---|
| FM.EDIT.SELECT_ALL | Select All (Shift+Grey +, Ctrl+A) | |
| FM.EDIT.DESELECT_ALL | Deselect All (Shift+Grey -) | |
| FM.EDIT.INVERT | Invert Selection (Grey *) | |
| FM.EDIT.SELECT_MASK | Select by a name mask (Grey +) | |
| FM.EDIT.DESELECT_MASK | Deselect by a name mask (Grey -) | |
| FM.EDIT.SELECT_BY_TYPE | Select by Type (Alt+Grey +) | |
| FM.EDIT.DESELECT_BY_TYPE | Deselect by Type (Alt+Grey -) | |
| FM.EDIT.CLIPBOARD | Copy (Ctrl+C, Ctrl+Insert) | Puts the selected names on the clipboard as text, and the files too; Cut and Paste of files. |

## View menu

| ID | Action | Notes |
|---|---|---|
| FM.VIEW.MODES | Large Icons, Small Icons, List, Details (Ctrl+1..4) | Each panel's mode is kept for the next start. |
| ZPF.VIEW.TREE | Tree View (Ctrl+5) | Folders expand in place and items can be selected at any depth. Asks before a command removes items hidden in collapsed folders. |
| FM.VIEW.SORT | Sort by Name, Type, Date, Size, or Unsorted (Ctrl+F3..F7) | Also by clicking a column header; the same column again reverses the order. |
| FM.VIEW.FLAT | Flat View | Lists the items of every subfolder; one setting for folders on disk and one for archives. |
| FM.VIEW.TWO_PANELS | 2 Panels (F9) | |
| FM.VIEW.TIME | Time precision and UTC | |
| FM.VIEW.TOOLBARS | Toolbars: Archive, Standard, Large Buttons, Show Buttons Text | |
| FM.VIEW.OPEN_ROOT | Open Root Folder (\\) | Opens Volumes. |
| FM.VIEW.UP | Up One Level (Backspace) | Also the Up button. |
| FM.VIEW.FOLDERS_HISTORY | Folders History (Alt+F12) | |
| FM.VIEW.REFRESH | Refresh (Ctrl+R) | Keeps the focus and the selection. |
| FM.VIEW.AUTO_REFRESH | Auto Refresh | Watches the panel's folder, and an open archive, for changes. |

## Favorites

| ID | Action | Notes |
|---|---|---|
| FM.FAV.SET | Add folder to Favorites as Bookmark 0..9 (Alt+Shift+0..9) | |
| FM.FAV.OPEN | Open Bookmark 0..9 (Alt+0..9) | An empty bookmark opens Volumes. |

## Tools

| ID | Action | Notes |
|---|---|---|
| FM.TOOLS.OPTIONS | Options | Its pages are under [Options](#options). |
| FM.TOOLS.BENCHMARK | Benchmark | |
| FM.TOOLS.TEMP_DIR | Delete Temporary Files | Lists 7zpfm's own temporary files. |

## Help

| ID | Action | Notes |
|---|---|---|
| FM.HELP.CONTENTS | Help Contents (F1) | A built-in guide that works offline. |
| FM.HELP.ABOUT | About | |
| ZPF.HELP.CAPABILITIES | macOS Capabilities | macOS only, no core part. Lists what macOS does not offer. |

## Toolbars

| ID | Action | Notes |
|---|---|---|
| FM.TOOLBAR.ADD | Add | Add to Archive for the selected items on disk. |
| FM.TOOLBAR.EXTRACT | Extract | The selected archives, or the selected items of the open archive. |
| FM.TOOLBAR.TEST | Test | |
| FM.TOOLBAR.STANDARD | Copy, Move, Delete, Info | The File menu's commands. |

## Context menu and the 7-Zip submenu

| ID | Action | Notes |
|---|---|---|
| FM.CTX.FILE_MENU | Context menu (right-click, Shift+F10, Menu key) | The File menu's commands. |
| FM.CTX.OPEN_ARCHIVE | Open archive, and open as *, #, #:e, 7z, zip, cab, rar | Opens it in the same panel. |
| FM.CTX.EXTRACT | Extract files... | With Shift held, the extended commands. |
| FM.CTX.EXTRACT_HERE | Extract Here | |
| FM.CTX.EXTRACT_TO | Extract to "name/" | Removes a duplicated root folder unless Options turns that off. |
| FM.CTX.TEST | Test archive | |
| FM.CTX.ADD | Add to archive... | |
| FM.CTX.ADD_TO_NAME | Add to "name.7z" or "name.zip" | No dialog, the default settings; an existing archive is updated. |
| FM.CTX.EMAIL | Compress and email; Compress to "name.7z" or "name.zip" and email | Linux: through `xdg-email`. macOS: opens a compose window and never sends. |
| FM.CTX.HASH | CRC SHA submenu | For items on disk and inside archives. |
| FM.CTX.HASH_GENERATE | SHA-256 -> name.sha256 | |
| FM.CTX.HASH_TEST | Checksum: Test | Checks files against a checksum file. |

## Add to Archive

| ID | Action | Notes |
|---|---|---|
| FM.ADD.RUN | Add to Archive dialog and archive creation | Name, format, level, method, dictionary, word size, solid block, threads. Lists the archives added to before. |
| FM.ADD.UPDATE_MODE | Update mode | Add and replace, update and add, freshen, synchronize. |
| FM.ADD.PATH_MODE | Path mode | Relative, full or absolute; gzip, bzip2 and xz store the file name only. |
| FM.ADD.VOLUMES | Split to volumes | Volumes are always new; an existing first volume is refused. |
| FM.ADD.ENCRYPT | Password and encryption | Password, method, encrypt file names, show password. |
| FM.ADD.PARAMS | Parameters | Free text for the engine, at most 4096 bytes. |
| FM.ADD.OPTIONS | Options dialog | Links, times and their precision, access time (not kept on macOS). |
| FM.ADD.DELETE_AFTER | Delete files after compression | The archive is compared with the sources before any is deleted. |
| FM.ADD.MEMORY | Memory usage and its limit | Estimates for compressing and decompressing; OK refuses settings over the limit. |
| FM.ADD.INTO_ARCHIVE | Copy, paste or drop items into an open archive | Asks first. |
| ZPF.ADD.EMPTY_NAME | An empty archive name is refused | "Incorrect archive path". |

## Extract and Test

| ID | Action | Notes |
|---|---|---|
| FM.EXTRACT.RUN | Extract dialog and extraction | Destination, name, path mode, overwrite mode, password. Lists the folders extracted to before. |
| FM.EXTRACT.ABSOLUTE | Absolute pathnames when extracting | Stored absolute paths go to those places, after a question when that is outside the destination. |
| FM.EXTRACT.ELIM_DUP | Eliminate duplication of root folder | |
| FM.EXTRACT.MULTI | Extract several archives at once | One that does not open is listed and the next extracted; each * in the folder is each archive's name. |
| FM.TEST.RUN | Test archives | Archives, and items inside an archive. |

## Dialogs and questions

| ID | Action | Notes |
|---|---|---|
| FM.DLG.PASSWORD | Password question | With Show password. |
| FM.DLG.REPLACE | Replace question | Yes, Yes to All, No, No to All, Auto Rename, Cancel, with sizes and times. |
| FM.DLG.PROGRESS | Progress window | Pause, Background, Cancel (confirmed), times, speed, sizes, ratio, current item, messages with Copy. |
| FM.DLG.MESSAGES | Messages after an operation | Listed in the progress window; why it failed is the last row. |
| FM.DLG.MEMORY | Memory-limit question before unpacking | Allow or skip; the limit is kept for later operations. |
| FM.DLG.COPY | Copy and Move destination dialog | Lists the destinations used before. |
| FM.DLG.BROWSE | Browse for a folder | The system's folder chooser; no core part. |
| FM.DLG.NESTED_UPDATE | "File was modified. Update it in the archive?" | On leaving a changed nested archive, and after an edited file changes. |
| ZPF.NESTED.YES_NO | That question offers Yes and No only | |
| FM.DLG.VIRUS_NAME | Names padded with long spaces are refused | Also names with direction or control characters; the name is shown escaped. |
| FM.HASH.RESULT | Checksum results | Sums, sizes and errors, and each file's sum. |

## Panels

| ID | Action | Notes |
|---|---|---|
| FM.PANEL.ADDRESS | Path box | A typed path opens at its nearest existing folder; the drop-down lists the path's folders. |
| FM.PANEL.NAVIGATE | Move through folders, archives and archives inside archives | Enter, Backspace, double-click, Up. |
| FM.PANEL.VOLUMES | Volumes | The mounted volumes, above `/`, with their sizes, free space and file systems. |
| FM.PANEL.COLUMNS | Columns | Choose, resize and reorder; kept per folder type. |
| FM.PANEL.STATUS | Status bar | Selected count and size, the focused item's size and time, free space. |
| FM.PANEL.DND | Drag and drop | Between panels and with other applications, archive members included; a right-button drag offers a menu. |
| ZPF.DRAG.COMPAT | Archive drag compatibility mode | An option: archive members are extracted before a drag instead of on drop. On Linux, also used when there is no session bus. |
| FM.PANEL.KEYS | Keyboard selection | Insert, Space, Shift+arrows, Grey keys, alternative selection mode. |
| FM.PANEL.MOUSE | Mouse selection | Click, Ctrl-click, Shift-click, the selection band. A right-click selects the item it is on, or keeps the selection when the item is in it. |
| FM.PANEL.COPY_SAME | Copy to the same folder (Shift+F5) | Items on disk only. |
| FM.PANEL.MOVE_SAME | Move within the same folder, or rename (Shift+F6) | Items on disk only. |
| FM.PANEL.SAME_FOLDER | Other panel opens this folder (Alt+Up) | |
| FM.PANEL.SUB_FOLDER | Other panel opens the focused folder (Alt+Left, Alt+Right) | |
| FM.PANEL.FOCUS_PATH | Focus the left or right path box (Alt+F1, Alt+F2) | Ctrl+L focuses the current panel's. |
| FM.PANEL.SWITCH | Switch panels (Tab) | |
| FM.PANEL.VIEW_STATE | View settings kept per folder type | Columns, sort and mode. |

## Options

| ID | Action | Notes |
|---|---|---|
| FM.OPT.SYSTEM | System page: file associations | For the current user: MIME defaults on Linux, Launch Services on macOS. Applied on Apply. |
| FM.OPT.SHELL | 7-Zip page: context-menu integration | Linux: Dolphin service menus. macOS: Finder Services. Cascaded menu, icons, eliminate duplication, which items show. |
| FM.OPT.WORKDIR | Folders page: working folder | System temporary folder, current folder or a chosen one, optionally for removable drives only; also whether Delete uses the Trash. |
| FM.OPT.EDITOR | Editor page | View, Editor and Diff programs. |
| FM.OPT.DISPLAY | Settings page | Show "..", real file icons, full-row select, grid lines, single-click open (which also selects the row the pointer rests on), alternative selection. |
| FM.OPT.LARGE_PAGES | Use large memory pages | Not on macOS. Linux huge pages, falling back to ordinary pages. |
| FM.OPT.MEM_LIMIT | Memory limit for unpacking | Applies to RAR5 and RAR7 dictionaries, as in 7-Zip. |
| FM.OPT.LANGUAGE | Language page | Applied after a restart; includes Automatic (system locale). |

## Starting and the desktop

| ID | Action | Notes |
|---|---|---|
| FM.START.PATH | Start with a path | Opens a folder or archive. On Linux, one that does not open is reported and 7zpfm exits. |
| ZPF.START.MAC_STAY_OPEN | macOS stays open when the start path fails | macOS only. The failure is reported and the panel shows the folder holding the path. |
| FM.START.TITLE | The window's title | The current panel's folder; an operation's percentage and name while its window is open. |
| FM.START.RESTORE | Restore the window | Size, panels, split, each panel's folder and view mode. |
| ZPF.START.SAVED_FOLDER_FALLBACK | A saved folder that does not open | Reported, and the folder above it, or Volumes, shown instead. |
| ZPF.START.SETTINGS_CORRUPT | A damaged settings file | Named once at startup and never written over. |
| ZPF.START.SETTINGS_UNSAVABLE | Settings that cannot be saved | Reported at startup. |
| ZPF.LANG.START | Language at startup | The saved language, else the system's; a catalog that does not load is named. A right-to-left language lays the window out right to left. |
| ZPF.CLI.VERSION_RESET | `--help`, `--version`, `--reset-settings local\|shared\|all` | |
| ZPF.DESKTOP.RECEIVER | Opening from the desktop | Linux: file associations and Dolphin service menus. macOS: Launch Services, Finder Services and the Dock. |
| ZPF.MAC.DOCK_PROGRESS | Dock progress | macOS only: orange while paused, red after errors. On Linux, the Plasma taskbar shows progress. |

## Commands 7-Zip has that 7zpfm does not

| ID | Command | Notes |
|---|---|---|
| FM.FILE.ALT_STREAMS | Alternate streams | A Windows feature; the command is disabled. |
| FM.FILE.VERCTRL | Version-control commands | |
| FM.CTX.SYSTEM | Windows shell System submenu | |
| FM.ADD.NT_OPTIONS | Store NTFS alternate streams and file security | Shown disabled with the reason. |
| FM.ADD.SFX | Create SFX archive | Shown disabled with the reason. |
| FM.ADD.SHARED | Compress shared files | Files open for writing can always be read here. Linux shows it checked and disabled; macOS leaves it out. |
| FM.EXTRACT.SECURITY | Restore file security | Shown disabled with the reason. |
| FM.PANEL.NETWORK | Network browser | Mounted network folders are reached as paths and through Volumes. |
| FM.OPT.ZONE_ID | Propagate Zone.Id stream | macOS carries the quarantine attribute instead (ZPF.SAFETY.QUARANTINE); Linux has no equivalent. |
| FM.OPT.SYSTEM_MENU | Show system menu | Adds the commands of Windows' own context menu. |
| FM.OPT.SHELL32 | (32-bit) shell integration | For Windows' 32-bit programs. |
| | Benchmark 2 | Built only for Windows CE in 7-Zip. |

# What holds during use

These are not commands. They hold whatever the user does.

## Safety and integrity

| ID | Behaviour | Notes |
|---|---|---|
| ZPF.SAFETY.CONFINED_EXTRACT | Extraction stays inside the destination | Never follows a link out of it. Absolute pathnames asks first, and never follows a link the archive makes. |
| ZPF.SAFETY.PERMISSIONS | Files get at most read, write and execute bits | No setuid, setgid or sticky bits on extracted or copied files; temporary copies for View, Edit and Diff are not executable. |
| ZPF.SAFETY.QUARANTINE | Quarantine is carried over | macOS only: everything extracted from a quarantined archive is quarantined; a source whose quarantine cannot be read is not extracted or copied. |
| ZPF.SAFETY.OPEN_ASK | Asks before handing a program or script to the system | Cancel is the default; disguised names are refused. |
| ZPF.SAFETY.SPLIT_REGULAR | Split and Combine read regular files only | A link is refused before anything is written. |
| ZPF.SAFETY.HASH_SPECIAL | Hashing skips pipes, devices and link loops | Each is counted under Errors. |
| ZPF.HASH.DAMAGED_MEMBER | A damaged archive member is left out of the sums | It is listed and counted. |
| ZPF.SAFETY.TEXT_CAP | Text from an archive is cut at 128 KiB | An item path longer than that is refused as too long. |
| ZPF.SAFETY.HOSTILE_ARCHIVE | A damaged or hostile archive is refused, or read with its errors, never a crash | |

## Copies, moves and archive changes

| ID | Behaviour | Notes |
|---|---|---|
| ZPF.TRANSFER.TYPED_ARCHIVE_DEST | A typed archive path as the Copy or Move destination copies into that archive | |
| ZPF.TRANSFER.SELF_FOLDER | A copy or move into its own subfolder is refused before it starts | |
| ZPF.TRANSFER.MOVE_COPY_DELETE | A move to another disk copies, checks the sources are unchanged, then deletes them | On one disk it renames. |
| ZPF.TRANSFER.MOVE_PARTIAL_KEEPS | A move to another disk that left anything out deletes nothing | Each item left out is listed with its reason. |
| ZPF.TRANSFER.REPLACE_ATOMIC | A replacing file is written beside the old one, then swapped in | |
| ZPF.TRANSFER.MOVE_OUT_OF_ARCHIVE | Moving out of an archive extracts, then deletes the members | Asks first, naming the archive; not out of a nested archive. |
| ZPF.DELETE.FLAT_FOLDER | Deleting a folder row in Flat View inside an archive removes that entry alone | |
| ZPF.NESTED.TYPED_DEST | A typed destination inside a nested archive writes the change up through each enclosing archive | |
| ZPF.CASE_TWINS | Two archive items whose names are one name on disk | The second meets the replace question; Auto Rename keeps both. |
| ZPF.CHANGE.FREE_SPACE | A change to an archive that cannot fit stops before writing | |
| ZPF.VOLSET.NO_UPDATE | Volume sets, and archives with data after their end, are not changed | |
| ZPF.RAR.READ_ONLY | RAR is read only | Never offered as a format to create. |
| ZPF.EDIT.READONLY_REASON | A read-only archive gives its reason | Disabled commands say why. |

## Extraction

| ID | Behaviour | Notes |
|---|---|---|
| ZPF.EXTRACT.STAGED | Extracts into a private folder first; replace questions come after the archive is read | A file whose writing fails part way is not kept. |
| ZPF.EXTRACT.CANCEL_KEEPS | Cancel keeps what was extracted and asks nothing more | Nothing existing is replaced after a cancel. |
| ZPF.EXTRACT.MODE_TIME_ERRORS | Items whose permissions or times could not be set are listed | |
| ZPF.EXTRACT.HARDLINK_COPIES | Hard links across a mount point become copies | |

## Passwords, cancelling and messages

| ID | Behaviour | Notes |
|---|---|---|
| ZPF.PASSWORD.RETRY | A remembered password that fails for another item is asked about once | A password you type is asked for once and, when wrong, reported. |
| ZPF.PASSWORD.NO_LAUNCH | A wrong password when opening launches nothing | |
| ZPF.CANCEL.STOPS | Cancel stops an operation at its next step | What it had finished stays; a changed archive is replaced only by a finished one. |
| ZPF.OPEN.DAMAGED | Open and Open Inside say why a damaged archive does not open | It is not handed to another program. |
| ZPF.MESSAGES.DETAIL | Error messages name the item and give the reason | |
| ZPF.I18N.ALL_MESSAGES | Every message is translated | Engine messages, units and system reasons included. |

## Names, paths and settings

| ID | Behaviour | Notes |
|---|---|---|
| ZPF.PATHS.LONG | Paths longer than the system takes in one call are reached | Up to 1,024 folders deep. |
| ZPF.NAMES.BYTES | A file name that is not UTF-8 is shown and can be opened | Linux. macOS file systems refuse such names, except network mounts. |
| ZPF.SETTINGS.NO_IMPLICIT_WRITE | Reading settings never writes the settings file | Only a save writes it. |

## Memory, resources and speed

| ID | Behaviour | Notes |
|---|---|---|
| ZPF.MEMORY.STOP | An operation that runs out of memory stops and says so | |
| ZPF.MEMORY.FATAL_EXIT | A small allocation that fails outside an operation ends 7zpfm | With "7zpfm: out of memory" on standard error and exit status 1. |
| ZPF.MEMORY.POOLED | File copies and reads reuse 64 KiB buffers from one pool | At most eight are kept idle. |
| ZPF.RESOURCES.DESCRIPTORS | No files are left open after an operation, and none are passed to programs 7zpfm starts | |
| ZPF.RESOURCES.PROCESSES | Every program 7zpfm starts is collected when it ends | |
| ZPF.RESOURCES.TEMP_FILES | Temporary files go once used | Extraction stages, work folders and temporary copies. |
| ZPF.PERF.WORKER | Operations and archive opens run off the window's thread | The window keeps responding and shows progress. |
| ZPF.PERF.SLOW_LISTING | A count or listing that takes more than half a second shows a window with Cancel | View (F3) on folders, Flat View on disk, Tree View's Expand All and Collapse All. |
| ZPF.PERF.AUTO_REFRESH | Auto Refresh shows a change 0.18 seconds after it | After a slower refresh it waits as long as that refresh took, so the window is free at least half the time. |
| ZPF.PERF.LINEAR | No work grows quadratically with what an archive controls | Names are indexed once and folders held without recursion, however deep; folder walks keep a fixed number of files open. |
| ZPF.PERF.LZMA | LZMA decompression is as fast as 7-Zip's | Benchmark's decompression rating matches 7-Zip's on the same machine. x86-64 and Apple Silicon use 7-Zip's assembly LZMA decoder, and x86-64 also its match finder; without them decompression was 20 to 40% slower. |
| ZPF.PERF.HISTORY_CAP | Each dialog's history list holds at most 16 KiB | A path longer than 4096 bytes is not kept. |
