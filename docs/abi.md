# Internal C interface

7zpfm links the engine, portable presentation models and one native backend into
one executable. The C interface in `port/abi/` is the boundary between those
components. It is also exercised through a developer-only shared engine. There
is no separately distributed engine library or codec plugin ABI.

The declarations and their contract comments are authoritative. Start with
[`zpfm.h`](../port/abi/zpfm.h), then include the component headers needed by the
workflow. Qt calls the engine through `ZPF_CALL` in
`port/backends/linux/engine_link.h`, the loader every Linux frontend shares:
directly in the release executable, through a link table in standalone
developer builds, which load the engine library at run time; one entry list
feeds both. Swift imports the headers as `CZpfm` and
wraps them in `port/backends/swift/Zpfm.swift`. Neither backend passes toolkit
objects, upstream COM objects or wide strings across the boundary.

## Negotiate before use

Require `zpfm_abi_version() == ZPFM_ABI_VERSION` before opening a context. Require
the relevant bits from `zpfm_caps()` with a bitwise mask, not equality against a
hard-coded mask. RAR capability means decoding. An absent capability must disable
or hide the corresponding action. A global bit is not permission to operate on
every handler, folder or selection.

The root ABI is version 2, which replaced context, format and settings scratch
with caller text buffers; `abi_exports.txt` lists its 56 dynamic exports,
including settings and layout settings. The root negotiation also serves
standalone developer builds, which load the engine library at run time. Presentation
models and subdirectory extensions link statically into the one executable, so
their versions are checked when a frontend compiles: `port/backends/abi_versions.h`
asserts the version of each component that both frontends are written against
(retained archive identities are at version 4, mutations at version 5). A version change
updates that list together with both frontends. Extensions report capability
bits only where support varies at run time, such as links, the per-view
mutation probe and large pages; support that every build has is not queried.

Where a POD carries `struct_size`, set it to exactly `sizeof` that type, including
the nested read callbacks in an update callback structure. This is not a prefix
compatibility mechanism. Preserve numeric IDs, signatures, layouts, ownership
and error meanings within a version. Breaking changes require a new component
version and coordinated consumers.
These rules hold from the first release on. Until then only 7zpfm's own
frontends and developer builds consume these interfaces, built from the same
tree: a changed meaning is made together with every consumer and needs no new
version.

## Values, ownership and threading

Engine results and property scalars use fixed-width 64-bit integers. Presentation
headers also contain C `int` selectors/results and geometry PODs; use their actual
declarations instead of assuming all families have the same signature.

Text is NUL-terminated UTF-8. Reject embedded NUL in native strings before passing
them to C, with `ZPFM_ERR_TEXT_NUL` (the engine never returns it; its words are
every frontend's): each frontend converts text for C in one place, Swift in
`Zpfm.swift` and Qt in `engine_text.h`. A name or a path is text too. A Linux file name is bytes: in its
text each byte that is not UTF-8 is upstream's escape character U+EF80 +
(byte - 0x80), and a name holding one of U+EF80..U+EFFF itself has three, one
per byte, so a name read from the interface names the same file when it is
given back. macOS names are UTF-8, each its own text. A frontend that hands a
path to the system itself, or takes one from it (the command line, the
environment, a watch's event), converts it with `zpf_os_native` and
`zpf_os_text` (`zpfm_text.h`). Byte properties are opaque and can contain NUL. Inspect the property
kind before reading the union: NONE is absent, BOOL is 0/1, I64 is signed, U64
uses the signed member's bit pattern, STR is UTF-8 and BYTES is a pointer/length.
Reserved flags are zero. Root timestamp properties use FILETIME ticks, not Unix
seconds; the metadata extension additionally preserves precision and nanoseconds.

| Resource or result | Ownership and lifetime |
| --- | --- |
| Context | `zpfm_open` creates it; `zpfm_close` releases it and all its folders. |
| Folder | Owned by its context; `zpfm_folder_close` permits early release. |
| Context, format, folder, item and places STR | Copied into the caller's text buffer; owned by the caller. |
| Error and command registry strings | Immutable process lifetime. |
| Properties snapshot | Independent of the source context; rows live until snapshot close. |
| Retained archive identity | Explicitly freed; independent of the source folder/context. Its strings live until free. |
| Metadata handle | Explicitly closed; column descriptors live until close. Values are copied into the caller's buffer. |
| Settings text, blob, value name and list item | Copied into the caller's buffer; owned by the caller. |
| Presentation text | Borrowed until the model's next mutation/close; replace text until next begin/close. |
| Command plan step | Its strings are the plan's until its next step or its free, at any step. |
| Benchmark snapshot text | Borrowed until the next same-handle poll/close; close stops and joins. |
| Callback arguments | Borrowed only during that callback; copy before returning. |
| Caller arrays, buffers and callback user state | Caller-owned and alive throughout the synchronous call. |

Serialize access to a context and all its folders, each presentation model and each
benchmark. Format-property reads need no serialization. Settings
serialize internally but separate processes are last-snapshot-writer-wins.
Scheduler handles explicitly support concurrent worker coordination; this does
not make folder/model handles thread-safe. Swift's `Engine` is deliberately not
`Sendable`; use one serial executor for it and its folders. Both frontends give
each worker its own context: a Qt archive open runs on a worker context that the
folder model adopts with the opened folder. Builds with `ZPF_CONTEXT_GUARD`
(on by default in Debug builds) stop the process when a second thread
enters a context or one of its folders while another thread is inside a call.

Callbacks run synchronously, within the call they are given to, and are not
retained: all have returned when that call returns. An operation's callbacks
run one at a time, each ending before the next starts, but not all on the
calling thread: as upstream's own window is called, its threads call the
progress, the events and the installed size observer
(`zpf_archive_progress_install`) too: a multithreaded Zip Add's coder threads,
a 7z update's repack decoder thread, the filter coder's thread (BCJ, ARM64,
Delta and the like) of a 7z Add or extraction, and the threads of a
multithreaded LZMA2, xz or BZip2 coder or decoder. A callback depends on
neither its thread nor that thread's own state; the core reads what is
installed for an operation (its size observer, its memory request function)
on the thread that runs it. Do not re-enter or close the active context,
mutate input storage, or let exceptions cross C. Copy data into a synchronized worker snapshot, then dispatch native UI
updates on the UI thread. Do not update widgets directly from a worker callback.
Progress cancellation is cooperative: return nonzero. Pause by blocking the
worker callback with appropriate synchronization. Join workers before freeing
callback state or closing their scheduler. Password callbacks supply borrowed
UTF-8 copied by the core; keep the storage alive until it has been consumed.

## Errors and partial results

Most engine operations return `ZPFM_OK` or a negative `ZPFM_ERR_*`. Count, size,
flag and presentation functions have their own conventions. Component-local error
numbers can overlap; interpret them using the producing header. Archive creation,
transfers, hashing and checksum generation also have positive outcomes: finished
with omissions, or (moves and source deletion) finished with sources retained.
Do not turn those into either complete success or an ordinary pre-commit failure.

`ERR_ACCESS` means permission was denied on an input or a destination, and
`ERR_READ` that an input could not be read for another reason; neither is
reported as a write failure. Inputs that cannot be listed or opened are handled
as upstream's file manager handles them, and each one left out is reported with
`ZPFM_UPDATE_INPUT_SKIPPED` (`ZPF_ARCHIVE_INPUT_SKIPPED` is the same kind) and
its reason:

- Archive creation and copies into an archive leave out both, storing an
  unlistable directory without its contents. Archive creation also leaves out,
  as upstream's scan does, an entry that cannot be examined (in a folder that
  can be listed but not searched), a selected item that has gone, and a link
  whose target cannot be read. Both leave out a named pipe, device or socket,
  selected, in a folder or reached through a link (`ZPFM_ERR_NOT_REGULAR`); with
  nothing left there is no archive (`ZPF_ARCHIVE_NO_INPUTS`).
- Archive creation is stopped by a file that opens and then fails to read: it
  is named with `ZPFM_UPDATE_ERROR`, and no archive is made or changed. It is
  not stopped by a file that changes during
  the run, which is archived as it was read and named with
  `ZPF_ARCHIVE_SOURCE_CHANGED`.
- A filesystem copy creates an unlistable directory empty, with default
  permissions, and goes on; it leaves out a named pipe, device or socket
  (`ZPFM_UPDATE_INPUT_SKIPPED` with `ZPFM_ERR_NOT_REGULAR`) and goes on too. It
  stops at a file it cannot open or read and names it in a `ZPFM_UPDATE_ERROR`
  event.
- Hashing follows links, as upstream does, and leaves out what it cannot find,
  list, open or read: a selected item that has gone, a dangling link, a FIFO or
  device, a link back into a folder being walked, a file whose read fails. It
  reports `Errors: N` and goes on. Inside an archive each member is hashed as a
  stream, a link member as its stored data; a damaged member is reported with a
  `ZPFM_UPDATE_ITEM_ERROR` event and left out the same way. Checksum generation
  leaves out the same inputs, except that a read failure after a file was
  opened stops it and nothing is written, as upstream's update stops. The hash
  text entry points take update callbacks for these events.
- Archive items whose names the destination filesystem treats as one (names
  that differ only in case or Unicode normalisation, on a case-insensitive
  volume) are never merged. `zpf_extract_batch` and retained-view extraction stage
  each later item separately and put it through the collision choice with its
  own data, as upstream asks about it; so do copies and moves out of an
  archive (`zpf_operation_transfer_ask`). A copy or move into another archive,
  which asks nothing, leaves it out and reports it with `ZPFM_ERR_EXISTS`, and a
  move then deletes no member.
- An operation that left something out returns `ZPFM_COMPLETED_WITH_OMISSIONS`
  (archive creation: committed-with-omissions). A move that left something out
  returns `ZPFM_COMPLETED_SOURCES_RETAINED` and deletes none of its sources; a
  Flat filesystem move copies every item before deleting any. Within one
  filesystem a move renames each item instead, and only what it lists, or a file
  skipped as the answer to its question, stays.

A destination that cannot be written is named with the system's reason:
`ZPFM_ERR_ACCESS`, `ZPFM_ERR_NO_SPACE`, `ZPFM_ERR_TOO_LARGE`,
`ZPFM_ERR_NAME_TOO_LONG` (a name longer than the system takes, which names an
input too; a path of any length is reached, below), or `ZPFM_ERR_WRITE` for
any other. An item upstream's extraction could not write keeps the reason its
message gives. An archive update names its temporary archive
as upstream's update does, in a `ZPFM_UPDATE_MESSAGE`: `cannot open file` with
the path it could not create, and `cannot move the file` with the temporary and
archive paths when it cannot put the result in place. A temporary archive that
runs out of space or size is named in a `ZPFM_UPDATE_ERROR` with that reason,
and an archive that changed under the update with `ZPFM_ERR_CHANGED`. The
archive is left as it was. A checksum file, the folder that multi-volume
output is made in, and an archive edited through a view are named the same
way when they cannot be written; an archive edited through a view is named
itself in place of the private stage its update was written in.

A refusal says why where the item or place is the reason: `ZPFM_ERR_LONG_PATH`
for an operation in a folder an archive's listing names `[LONG_PATH]` and for
a bookmark of a path longer than 7zpfm keeps, `ZPFM_ERR_FOLDER_LINK` for an
item below a folder that is now a symbolic link (not followed, the item named
with it), `ZPFM_ERR_NOT_REGULAR` for a link or special file where only
regular files are read (Split, Combine, Test on disk) and for a folder named
for a scratch copy (`zpf_operation_read_extract_scratch`), and
`ZPFM_ERR_DUPLICATE_NAME` for an operation on one of two archive items of one
name (Rename, Comment, Delete, Move, Open Inside, a copy handed to another
program), which names items rather than rows: the item is named with it
(Comment's refusal comes as the comment is read, whose callbacks carry no
events: the reason alone).
Copy, Extract, Test and hash take every item of the name. `ZPFM_ERR_NOT_SUPPORTED`
("Operation is not supported.", upstream's words) is left for what an engine
build, handler or place cannot do.

Paths longer than the system takes whole are reached: the operating system's
edge makes a call the system refuses for its path's length (ENAMETOOLONG, at
PATH_MAX bytes) one part at a time, for a path of up to 1,024 names, so the
engine's operations do not fail for a path's length alone below that; a deeper
path, and a single name longer than the system takes, fail
`ZPFM_ERR_NAME_TOO_LONG`. A frontend's own calls to its toolkit are its own
(docs/limitations.md).

System limits are reported as what they are: `ZPFM_ERR_TOO_MANY_FILES` (no
descriptor free), `ZPFM_ERR_NO_MEM`, `ZPFM_ERR_THREAD` (a thread the operation
needs could not be started; the words of upstream's benchmark, "Can't create
thread") and `ZPFM_ERR_IO` (an input/output error where the engine does not
say whether it read or wrote).

Test goes on past an item that fails and an archive that cannot be opened or
tested, as upstream does, and reports each with its path: an item with
`ZPFM_UPDATE_ITEM_ERROR` (or `ZPFM_UPDATE_ENCRYPTED_ERROR`), after the
archive's path once for archives on disk, and an archive with
`ZPFM_UPDATE_ERROR` (a retained view reports the failures of its final password
attempt only).
Its result is then the first failure. A filesystem selection is read as
upstream's Test reads it: a folder is tested as the files inside it, in name
order; an item that has gone is left out; a link, a special file or a folder
that cannot be listed is reported and the rest goes on; with nothing left,
"Cannot find archive". Repacking a damaged solid 7z block for an update names
the member with its reason and leaves the archive as it was; data after the end
of the block is a warning, `ZPFM_UPDATE_DATA_AFTER_END` with the member's name,
which the frontends list as upstream's warning in the user's language, and the
update goes on. Delete and the other operations stop with the reason.

Testing or extracting archives from a folder reports each archive's open errors
and warnings first, as upstream's `OpenResult_GUI` words them, in one
`ZPFM_UPDATE_MESSAGE` that names the archive: missing end data, data after the
end, an archive of another type than its name says, a member level that did not
open. Such an archive is still tested or extracted but counts as failed
(`ZPFM_ERR_UNEXPECTED_END` or `ZPFM_ERR_DATA`) and is not reported as Ok. A file
that does not open as an archive is reported the same way, with the type it
was expected to be (`ZPFM_ERR_NO_FORMAT`). The `_text` entry points translate
these reports. `zpf_open_errors_text` gives what upstream's panel shows once it
has opened an archive with a level it could not open, or, for a context whose
last open failed as an archive, why; a frontend shows it as plain text.

A RAR archive that needs more decoder memory than the limit asks through the
request function installed for the calling thread (`zpf_memory_request_install`),
as upstream's dialog asks: allow it or skip the archive, which is then reported
with `ZPF_EXTRACT_ERR_MEMORY_LIMIT` while the other archives go on; with either,
a new limit (0 to 2^30 GiB, 0 being the decoder's own, read from the field by
`zpf_memory_limit_parse`) may be saved for later operations. The request names
the archive only when several are processed, and a file only when the engine
names one. Without a request function the archive is skipped. The dialog's
controls and its answer are the core's for every frontend
(`zpf_memory_request_answer`, upstream's CMemDialog): the limit field's range
and first value, Allow chosen first unless the memory is too small, Repeat
shown only when the request names an archive or an item, the answer's limit,
and an answer to repeat, which the core gives again for the rest of the
operation without saving it again.

Extraction (`zpf_extract_batch`, retained-view extraction, and copies and moves
out of an archive) also goes on past an item that fails, as upstream's file
manager does:

- An item whose data fails is reported with `ZPFM_UPDATE_ITEM_ERROR`, its
  archive path and the reason (`ZPFM_ERR_CRC`, `ZPFM_ERR_DATA`,
  `ZPFM_ERR_UNSUPPORTED_METHOD`, `ZPFM_ERR_UNEXPECTED_END`,
  `ZPFM_ERR_UNAVAILABLE`, `ZPFM_ERR_HEADERS`, `ZPFM_ERR_DATA_AFTER_END`), and
  kept as written; upstream lists it as "CRC failed : <item>" in the words of
  its item list, and a result it has no words for as "Error #N : <item>"
  (`ZPFM_UPDATE_MESSAGE`). An item of an encrypted archive is reported with
  `ZPFM_UPDATE_ENCRYPTED_ERROR` and its own reason, which upstream lists with
  " : Wrong password?" (`ZPFM_ERR_WRONG_PASSWORD` when the handler says the
  password is wrong). A failure found after the items, such as a damaged solid
  block, is reported as `#N`. Extract and Test of archives on disk list the
  archive's path once before its first failing item (`ZPFM_UPDATE_MESSAGE`,
  `ZPFM_OK`), as 7zG does.
- Each item an operation is at is named with `ZPFM_UPDATE_ITEM` and its step
  (`ZPFM_STEP_*`: Extracting, Testing, Skipping, Reading, and an update's
  Adding, Updating and the others), and the archive it starts on with
  `ZPFM_UPDATE_ARCHIVE`, for the progress window's status, item and title
  (`zpf_operation_event_changes`). Its sizes reach the observer installed on
  the operation's thread (`zpf_archive_progress_install`).
- An item that cannot be written (a name too long, a folder that cannot
  replace a file, a link that would leave the destination) is reported with
  `ZPFM_UPDATE_MESSAGE`: upstream's own message, naming the item's destination
  path, shown as it is. The item is left out.
- A stop (cancel, a full disk, a read or write error) keeps what was extracted
  before it; after a cancel nothing is asked and nothing existing is replaced.
- The result is the stop's reason, or the first failure. A move with any
  failure deletes none of its sources, and an archive destination is not
  updated with a partial extraction.
- When an encrypted item fails after a password was given, its failure is
  reported, as upstream's. Only when the password was one the open archive
  remembered is the user asked, once, and the extraction starts over;
  declining reports the failure, and a cancel stays a cancel. Test of archives
  on disk asks once for all of them, as upstream's.
- `zpf_extract_batch` runs several archives as one operation, as upstream's
  Extract does: every archive must exist first; one that does not open is
  reported (one that is not an archive as Test reports it, any other with
  `ZPFM_UPDATE_ERROR` and its path) and the next is extracted; each '*' in
  the destination is that archive's name as its handler names it (upstream's
  DefaultName: "a.tgz" gives "a.tar"); each
  output folder is made once its archive opens (`zpf_extract_destination_make`:
  the folders that exist are taken through links, missing ones made without
  following links); a cancel, running out of memory, a full disk or a folder
  that cannot be made stops the batch, as upstream's Extract stops at them; a
  file the destination cannot take otherwise (one too large, a read-only
  filesystem) or a destination that cannot be opened ends that archive's
  extraction, listed, and the next is extracted, as upstream's ExtractResult
  goes on; an accepted password and "to all" answers carry over.
- Member names are kept as upstream keeps them on POSIX (':' and '\\'
  literally; "." and ".." parts dropped per item). An item name that a folder
  lists twice selects both members; the second goes through the collision
  choice like a case twin.
- Modes and times are set where the filesystem allows. One that cannot be set
  does not stop extraction or a copy: it is listed with `ZPFM_UPDATE_MESSAGE`
  ("Cannot set file attribute" or "Cannot set file time", the reason and the
  item) and counts as a failure, so the result is that failure and a move
  keeps its sources. A folder that already existed keeps its own mode and
  times. The macOS quarantine attribute stays mandatory: failing to set it
  stops the operation.

A folder that cannot be listed returns the reason (`ZPFM_ERR_ACCESS`,
`ZPFM_ERR_NOT_FOUND` or `ZPFM_ERR_READ`); one whose listing fails part way keeps
the entries read so far, as upstream's does. A folder whose entries cannot be
examined (read but no search permission) lists them by name and type only,
with no other values. Flat View lists everything it can read and goes past a
subfolder it cannot list. A panel refreshes a filesystem folder with
`ZPF_NAVIGATION_REFRESH`: one that can no longer be listed, or has gone, opens
empty, as upstream's panel shows it, and `zpf_navigation_unlisted` says why. A volume of a multi-volume set is found as upstream finds
it: a relative name that stays inside the archive's folder, following a
symbolic link to a regular file. One that cannot be opened stops the open with
its reason, and the context message names it. A set keeps a bounded number of
its volumes open, reopening the others as they are read. A volume that then
fails, opened again or read, stops what is reading it with its reason, and is
named: in an ERROR event for Test, hash and extraction, and in the context
message when `zpfm_folder_open` fails. An operation that opens archives itself
(Test or extraction of files) lists an archive that does not open by its own
name.

Use `zpfm_strerror` for a general message and `zpfm_last_message` for context detail.
Each open replaces the context message; a successful open leaves none.
The latter returns required bytes **including** NUL and supports a NULL/zero size
query. A buffer too small receives an empty text, never part of the message, as
every buffer function's (`zpfm_text.h`). Text-aware variants accept
application translation lookups. `zpfm_open` with unsupported options can return
an error **and a context** containing the diagnostic; close that context too.

`NOT_FOUND`, absent property values and `NOT_SUPPORTED` are distinct. An
archive or volume that changes while it is opened, and a stale retained archive
identity, return `ERR_CHANGED`. Cancellation is `ERR_ABORTED`.
CRC/integrity failures must not be displayed as successful verification. External
open fallback is allowed after `NO_FORMAT`, not after arbitrary read errors.

Failure is not universally atomic. Recursive delete can partially complete;
extraction can leave earlier published files; transfer can leave completed copies;
a multi-volume publication can leave named committed volumes. Refresh affected
views after writes, including failure. Staging protects uncommitted originals,
but is not a filesystem snapshot, hostile-writer lock or crash-atomic transaction.

Extraction and copying out of an archive stage the data once, in a private
`0700` directory named `.zpf-stage-…` inside the destination, and publish it
from there by link or rename. Nothing is written to the system temporary
directory. Before writing, the declared unpacked size of the selection is
compared with the destination's free space; when it cannot fit, the operation
returns `ZPF_EXTRACT_ERR_NO_SPACE` and writes nothing. Sizes that an archive
does not declare are not counted. Publication's temporary names and hard-link
anchors are made inside the stage, except in a folder on another mount (a
mount point inside the destination), where a temporary is made beside its
final name. The stage is removed once its data is published; a stage that
cannot be removed is listed ("Cannot remove folder : <reason> : <path>") and
counts as a failure of the operation. A stage left by a crashed process is
removed by the next operation that stages in the same directory on the same
machine, at any depth. A stage is known by its name's tag, keyed by the
machine's identity (macOS's host UUID, Linux's machine-id), which no archive
can reproduce; a machine without one removes no leftover. A destination
folder that cannot be opened is
named in a `ZPFM_UPDATE_ERROR` event with the reason (`ZPFM_ERR_NOT_FOUND`
when it does not exist); one that can be written but not listed is extracted
into all the same.

An archive edited through a view (`zpf_operation_mutation_*`) is read where
it is and written once: the update makes the new archive in a stage beside
the archive, on its filesystem, and the commit renames it over the archive.
The working folder option applies to the update's temporary archive, as it
does to upstream's update (by default the system temporary folder for an
archive on a removable drive), which is then copied into the stage. An edit
that keeps every item (rename, comment, create folder, a copy in that
replaces nothing) first checks that the archive's size is free there, and in
a working folder elsewhere; when it is not, it returns `ZPFM_ERR_NO_SPACE` in
a `ZPFM_UPDATE_ERROR` naming the archive (or that folder) before the changed
archive is written. Data on its way into an archive (files copied in, another
archive's items, a Flat copy, a written-back file) is staged once beside that
archive, after the same check against the files' sizes or the archive's
declared sizes, and is refused the same way. Deleting sources after
compression extracts the new archive beside it to compare it with the
sources, once their size is free there; otherwise every source is kept and
listed (`ZPF_ARCHIVE_SOURCE_RETAINED`) with `ZPFM_ERR_NO_SPACE`. A filesystem
copy makes a file that replaces another in a stage in its destination folder
(beside the file on another mount), a checksum file is written in a stage
beside it, and multi-volume output is made in a stage beside the volumes.
These stages are removed and reported as the extraction stage is; an edit
that fails also lists a stage it cannot remove, which may hold the changed
archive. The system temporary directory holds only a nested archive's private
copy, as upstream's temp folder does, and the temporary archives of a working
folder set there.

The engine's folder walks (extraction, copy, move, delete, Add's checks, Test
and hash of folders, folder size) keep a fixed number of descriptors open at
any depth, and read each folder's names before going into it.

## Browse, copy values and display

Open a context with NULL or empty options. `zpfm_folder_open` takes an absolute
filesystem/archive path without dot/dot-dot components, or `ZPFM_PATH_VOLUMES`.
A path ending in a symbolic link to a folder opens that folder, in every open
(a copy or move destination too).
Use `zpfm_folder_open_with_callbacks` for password/progress support. A
frontend runs an open through `zpf_password_run`: a password is asked for once,
and an open that fails as a wrong password makes it fail is
`ZPFM_ERR_WRONG_PASSWORD`; a failure that says why (memory, a read) keeps its
reason. Declining the question is a silent cancel, and so is a question not
asked because the operation was cancelled (a
frontend's question returns `ZPF_PASSWORD_DECLINED` or `ZPFM_ERR_ABORTED`).
Entering a nested archive asks its own questions. A frontend's question reads
`zpf_password_question_kind` in its callback, on the thread that calls it: a
question that reads an archive starts its Show password from
`Extraction/ShowPassword` and keeps a change, one that changes an archive
starts it off (`zpf_password_show_load`, `zpf_password_show_save`), as
upstream's.
Enumerate
with `zpfm_folder_get_num_items`, map display positions through
`zpfm_folder_get_order`, then query item properties using provider indices.
`zpfm_folder_resort` changes the core-materialized order; the toolkit must not
substitute its own comparator or treat a display row as a stable identity.

Property getters copy text into a buffer the caller supplies (`ZPFM_TEXT_RESULT`
in `zpfm.h`). A positive result is the capacity required, including the
terminator; a buffer that is too small receives nothing, so there is no
truncation. Text that comes from an archive is cut at 128 KiB: a longer value,
message or report line keeps its first 131,072 bytes or fewer, on a whole
character, and " ..." follows; a longer item NAME or PATH is
`ZPFM_ERR_NAME_TOO_LONG`. This complete C helper reads a NAME into caller storage. The caller
supplies a valid provider index and keeps context access serialized.

```c
#include "zpfm.h"

/* ZPFM_OK, a negative error, or the capacity out needs. */
int64_t copy_item_name(ZpfmFolder *folder, int64_t index,
                       char *out, int64_t capacity)
{
    ZpfmProp value = {0};
    int64_t rc = zpfm_folder_get_item_prop(folder, index, ZPFM_ITEM_PROP_NAME,
                                           &value, out, capacity);
    if (rc != ZPFM_OK) return rc;
    if (value.kind != ZPFM_KIND_STR) return ZPFM_ERR_DATA;
    return ZPFM_OK; /* out holds the NUL-terminated name */
}
```

Qt reads through `zpf_read_text` from `engine_link.h`, which retries once at the
reported capacity. Include `engine_link.h` and `QString`; this fragment belongs
in a function whose result is `int64_t`:

```cpp
std::string text;
ZpfmProp value{};
const int64_t rc = zpf_read_text(text, &value, zpfm_folder_get_item_prop, folder, index,
                                 ZPFM_ITEM_PROP_NAME);
if (rc != ZPFM_OK) return rc;
if (value.kind != ZPFM_KIND_STR) return ZPFM_ERR_DATA;
const QString name = QString::fromUtf8(value.v.str);
```

Production Qt calls through `ZPF_CALL` in `engine_link.h`: directly in the
release executable, through the link table in standalone developer builds. See
`folder_model.cpp` for
its QVariant/QString projection.

Swift imports `CZpfm` plus the generated `Constants.swift` bridge: the bridge
lets C evaluate `INT64_C` macros that the Swift importer cannot expose directly.
This standalone helper returns an owned string and keeps engine errors distinct
from a malformed property:

```swift
import CZpfm

enum NameReadError: Error { case engine(Int64), invalidProperty }

func copiedName(folder: OpaquePointer, index: Int64) throws -> String {
    var capacity: Int64 = 256
    while true {
        var buffer = [CChar](repeating: 0, count: Int(capacity))
        var value = ZpfmProp()
        let result = zpfm_folder_get_item_prop(
            folder, index, ZPFM_ITEM_PROP_NAME, &value, &buffer, capacity)
        if result > 0 {
            capacity = result
            continue
        }
        guard result == ZPFM_OK else { throw NameReadError.engine(result) }
        guard value.kind == ZPFM_KIND_STR else { throw NameReadError.invalidProperty }
        return String(cString: buffer)
    }
}
```

Production uses `EngineError` for translated diagnostics; `Property.read` in
`Zpfm.swift` reads every property kind this way, including unsigned bit
patterns and byte arrays. For inputs, use `withCString`
for one synchronous call, or separately owned UTF-8 buffers for an array spanning
a worker call. Never retain a pointer beyond its closure or pass display text
in place of an archive NAME identity.

## Choose the operation family

| Workflow | Headers under `port/abi/` and consumer contract |
| --- | --- |
| Folder navigation, formats, sort, selection, columns, commands | `zpfm.h`: snapshots and provider indices; marks, OS selection and focus are separate. Command availability is conservative for archive writes. `commands/zpfm_command_gate.h`: whether a command can run, and why not, for every frontend (`zpf_command_gate`), and what its key, Enter or a double-click says when it cannot, as upstream's keys say it (`zpf_command_refusal_text`). The tables every frontend builds from: the menu bar as upstream lays it out (`zpf_menu_layout_row`), every command's key on Linux and on macOS, which keys say a refusal in a box and which the path box passes on (`zpf_key_layout_row`, `port/specs/key_layout.inc`), and the toolbars' buttons with their words (`zpf_toolbar_layout_row`); 7zpfm's own menu rows, which upstream's layout lacks, in a second table beside it (`zpf_menu_own_row`, `port/specs/menu_own.inc`: Tree view's rows, the Sort By rows' columns, the Time submenu's rows, the file clipboard's commands); the panel's context menu as upstream's CFileMenu::Load lays it out after the 7-Zip entries (`zpf_context_layout_row`); and what a context menu opened for, so that a 7-Zip entry chosen once the panel moved or its selection changed is refused in one wording (`zpf_context_source`, `zpf_context_source_check`, `zpf_context_source_text`). |
| A command's steps | `commands/zpfm_command_plan.h`: a command's plan, for every frontend, made by the command's symbol from its panel, the two panels' folders, its own flags and argument, the settings store's reader and a result it names (`zpf_command_plan`, `ZpfPlanInput`): its steps in order, each a `ZpfPlanStep` (a box with its buttons and words, a dialog with its proposal, the run, a panel listed again with its focus, a panel's marks cleared), and after each step's result the next, as the core decides (`zpf_command_plan_next`), until the plan is done or freed (`zpf_command_plan_free`). The frontend shows the box or the dialog, runs the operation on its worker and lists the panel, and gives the result when the step ends, at once or later from its event loop. A box's or a dialog's result that is not one of its buttons is refused and the plan stays at its step; a plan that failed, out of memory among the failures, is over. One mechanism for the commands' plans, each moving onto it on its own. The first is the start (`"ZPF_START"`): from the panel that was active, `ZPF_START_TWO_PANELS`, the platform's `ZPF_START_STAY_OPEN` (macOS: a start path that does not open leaves 7zpfm open, `DIVERGENCES.md`), `ZPF_START_NO_PANELS` for a window without them, the start path, the store's reader and the layout's read, its steps open each panel (`ZPF_START_OPEN`, with the reach in `ZPF_START_REACH` and `ZPF_START_HIDDEN` for a hidden panel, whose listing is no visit), say a line in the status line (`ZPF_START_SAY`), show the window (`ZPF_START_SHOW`), show a box, and end, with `ZPF_START_EXIT` when 7zpfm ends without its window: panel 0, then panel 1 (the active panel 1 first when the start path is a file to open as an archive, upstream's `needOpenArc`, so that one that does not open ends 7zpfm before panel 0 opens), the start path in the active panel and each other panel's saved folder, Volumes then "/" where one does not open, and the layout's, a start path's, the settings file's and a saved folder's warnings in order. Extract's rows are upstream's commands: the menu's and the toolbar's (`"kMenuCmdID_Toolbar_Extract"`, every item when none is selected) and the 7-Zip submenu's (`"kExtract"`, `"kExtractHere"`, `"kExtractTo"`), for the panel's operated archives on disk or the items of an archive's view, with the other panel's folder when both show. Their steps: the Extract dialog (`ZPF_EXTRACT_PLAN_DIALOG`, for the toolbar's and `"kExtract"`), titled as upstream's ("Extract : " and the archive's path for one archive, "Extract" for several, a view's names joined), proposing the folder (`zpf_extract_proposal`: on disk the folder that holds one archive, as Flat View lists it, or the submenu's first; in a view the toolbar's takes the other panel's, the submenu's extracts beside the archive) and the separate folder's name (the archive's, the view's archive folder's, "*" for several), `ZPF_EXTRACT_PLAN_BATCH` for several archives on disk, its OK giving back the folder its fields name; the run (`ZPF_EXTRACT_PLAN_RUN`) into the folder the plan names ("folder/*" for several archives' own folders), with the folder Extract to "name/" makes beneath it and `ZPF_EXTRACT_PLAN_ELIM_DUP` when the 7-Zip options remove a duplicated root folder; and the panel listed again after any result (`DIVERGENCES.md`: from an archive's view the toolbar's lists the other panel). "SHA-256 -> name.sha256" (`"kHash_Generate_SHA256"`) runs at once (`ZPF_GENERATE_PLAN_RUN`) into the file named after the items with ".sha256" in their folder, `ZPF_GENERATE_PLAN_MERGE` merging an existing one without a question, then lists the panel again. Add's rows are upstream's too: the menu's and the toolbar's (`"kMenuCmdID_Toolbar_Add"`, which a drop also takes, its paths in `ZpfPlanInput`'s `items` and `count` and the folder it proposes the archive in as `argument`) and the 7-Zip submenu's (`"kCompress"`, `"kCompressEmail"`, `"kCompressTo7z"`, `"kCompressTo7zEmail"`, `"kCompressToZip"`, `"kCompressToZipEmail"`), for the panel's operated items on disk. Their steps: an item that cannot be examined said as "name : reason" (`zpf_compress_single_input`); the Add dialog (`ZPF_ADD_PLAN_DIALOG`, with `ZPF_ADD_PLAN_SINGLE` for one file and `ZPF_ADD_PLAN_EMAIL` for Compress and email), proposing the archive under upstream's name for the items with ".7z" and the one file's name, its OK giving back the archive's path, or upstream's defaults without it (`ZPF_ADD_PLAN_DEFAULTS`, the format and the archive's folder and name); Tree view's question before Delete files after compression, after the dialog (a question with `ZPF_ADD_PLAN_DELETING`, which the frontend answers Yes unshown while the box is off; No runs the shown items, `ZPF_ADD_PLAN_SHOWN`); for Compress and email the attachment's folder made (`ZPF_ADD_PLAN_ATTACH`, the typed name, on Linux as `zpf_mail_attachment_name` makes it); the run (`ZPF_ADD_PLAN_RUN`, the items named from the folder the step names, `ZPF_ADD_PLAN_MAIL_FIRST` handing the attachment to the mail program before any file is deleted); the attachment mailed (`ZPF_ADD_PLAN_MAIL`, `ZPF_ADD_PLAN_MADE` when the run made it) and, never handed out, removed (`ZPF_ADD_PLAN_DISCARD`); each failure said in a box titled "Add to Archive"; and the panel listed again after any result of the run. Copy To's and Move To's rows are upstream's OnCopy (`"IDM_COPY_TO"`, `"IDM_MOVE_TO"`, every item when none is selected; `"ZPF_COPY_SAME"`, `"ZPF_MOVE_SAME"`, the focused item on disk, said "Operation is not supported." elsewhere), with the other panel's folder when both show: Tree view's question for a move (`ZPF_TRANSFER_PLAN_HIDDEN`); the Copy or Move dialog (`ZPF_TRANSFER_PLAN_DIALOG`, `ZPF_TRANSFER_PLAN_MOVE`, `ZPF_TRANSFER_PLAN_SAME`) proposing upstream's offer, with the items' information, the items and the other panel's folder for the frontend's reading of the destination, its OK giving back the destination read; the move-out question with the items listed below it (`ZPF_TRANSFER_PLAN_MOVE_OUT`, `DIVERGENCES.md`); the run (`ZPF_TRANSFER_PLAN_RUN`); and after any result the panel listed for a move, Copy or Move to Same or one panel, the other panel unless Copy or Move to Same, and the panel's marks cleared unless Copy or Move to Same. Delete's rows (`"IDM_DELETE"`, `"ZPF_PERMANENT_DELETE"` for Shift) are upstream's DeleteItems: a refusal said as the key says it (`zpf_command_refusal_text`); Tree view's question (`ZPF_DELETE_PLAN_HIDDEN`); the question for the topmost operated items (`ZPF_DELETE_PLAN_CONFIRM`), its list below it the folder, a blank line and the names as the panel shows them; the run to the Trash, permanently or in an archive (`ZPF_DELETE_PLAN_TRASH`, `ZPF_DELETE_PLAN_DELETE`, `ZPF_DELETE_PLAN_ARCHIVE`), titled with the question's title, which the Trash's question takes; and the panel listed again, but not after an archive's cancelled change. Rename's, Create Folder's and Create File's rows (`"IDM_RENAME"`, `"IDM_CREATE_FOLDER"`, `"IDM_CREATE_FILE"`) are upstream's RenameFile, CreateFolder and CreateFile: a refusal said as the key says it (Create File in an archive is one, refused in this one place for every frontend); the name's box (`ZPF_NAME_PLAN_DIALOG`) with its title, caption and proposal, its OK giving back the name typed; in an archive's view a name it cannot take said before anything runs (`zpf_name_check`, in `zpf_mutate_failure_text`'s words); the run on disk (`ZPF_NAME_PLAN_RUN`, `zpf_mutate_path`'s arguments, the operation in `flags`) or in the archive's view (`ZPF_NAME_PLAN_ARCHIVE`); and the panel listed again, but not after a failed Create File or an archive's cancelled change, the item `zpf_mutate_focus` gives focused, alone after a Create that ran (`ZPF_PLAN_LIST_ALONE`, a LIST flag any plan may give). Comment's row (`"IDM_COMMENT"`) is upstream's ChangeComment: a refusal said; on disk the comment read from the folder's descript.ion as the plan is made, a failure said in its "Set Comment Error" words; in an archive's view the comment read by a run (`ZPF_COMMENT_PLAN_READ`), which gives it back; upstream's one-line box (`ZPF_COMMENT_PLAN_DIALOG`), `ZPF_COMMENT_PLAN_CHECKED` where it takes only a comment `zpf_operation_comment_check` accepts; the comment set (`ZPF_COMMENT_PLAN_SET` on disk, `ZPF_COMMENT_PLAN_ARCHIVE`); and the panel listed again with its marks and focus, but not after an archive's cancelled change. Link's row (`"IDM_LINK"`) holds its three rules (upstream's LinkDialog.cpp): its dialog (`ZPF_LINK_PLAN_DIALOG`) for the operated item, with the other panel's folder on disk, given again for an empty Link from; the link made while the dialog stays open (`ZPF_LINK_PLAN_RUN`); a link not made said in a box over it titled "7-Zip" (`ZPF_FRONTEND_TEXT_APP_TITLE`), then the dialog again, but out of memory making it ends 7zpfm at the fatal exit, Link being its dialog's action and no operation; and the panel listed again once a link is made. Split's and Combine's rows (`"IDM_SPLIT"`, `"IDM_COMBINE"`) are upstream's CApp::Split and CApp::Combine with SplitDialog's OnOK, for the one operated file on disk, with the other panel's folder when both show: Combine's parts checked before its dialog; the dialog (`ZPF_PARTS_PLAN_DIALOG`, `ZPF_PARTS_PLAN_SPLIT` for Split) titled as upstream's (`ZPF_PARTS_TEXT_SPLIT_TITLE`, `ZPF_PARTS_TEXT_COMBINE_TITLE`), proposing the other panel's folder on disk or the file's own with its '/', Combine's with its information (`ZPF_PARTS_TEXT_INFO`), its OK giving back the folder as typed and, for Split, the volume sizes read from the dialog still open (`ZPF_PARTS_PLAN_SIZES`); an incorrect size said in a box over the dialog (`ZPF_PARTS_PLAN_OVER`), then the dialog again; once it has closed, the file checked again, 100 volumes or more asked about (titled "Confirm Splitting", worded by `ZPF_PARTS_TEXT_CONFIRM`, Yes the default and alone going on), the folder typed taken against the one proposed and made, and Combine's output already there refused, each reason said in a box titled "7-Zip"; the run (`ZPF_PARTS_PLAN_RUN`: the file, the folder made and Split's sizes, Split's window titled with the file's name); and the panel listed again after any result (`DIVERGENCES.md`). Copy's and Cut's rows of files (`"IDM_EDIT_COPY"`, `"IDM_EDIT_CUT"`) and Paste's (`"IDM_EDIT_PASTE"`) are 7zpfm's own (`DIVERGENCES.md`); the clipboard's formats, written and read, stay each frontend's, and Paste's plan takes what the clipboard holds as the frontend read it (GTK's read is asynchronous), with `ZPF_PASTE_PLAN_OWN` for this process's own Copy or Cut, whose names are `items`, else another program's absolute paths, and `ZPF_PASTE_PLAN_MOVE` for a move. Copy's and Cut's steps: Tree view's question for Cut (`ZPF_CLIPBOARD_PLAN_HIDDEN`), the topmost operated items, an archive's view changed since it opened refused (`ZPF_FRONTEND_TEXT_SOURCE_CHANGED`) and on disk an item the core's check refuses; in an archive's view the export item made (`ZPF_CLIPBOARD_PLAN_STAGE`, a store that cannot make it said titled "7-Zip", "Can't create temp folder") and the items copied out into it (`ZPF_CLIPBOARD_PLAN_EXPORT`), the view checked again; the clipboard written (`ZPF_CLIPBOARD_PLAN_PUBLISH`: the folder, the names, the export's folder, Copy's names as text one a line, `ZPF_CLIPBOARD_PLAN_CUT`, `ZPF_CLIPBOARD_PLAN_MOVE` where other programs may move the files), its result `ZPF_CLIPBOARD_PLAN_REPLACED` when another program replaced the clipboard since the plan was made, said in `zpf_clipboard_changed_text`'s words; and after a replaced clipboard, a failure or a stale view, the export removed (`ZPF_CLIPBOARD_PLAN_DISCARD`), a failure said (`ZPF_FRONTEND_TEXT_REMOVE_FOLDER`), as after out of memory once the export is made, which then ends the plan. Paste's steps: another program's paths checked (`zpf_transfer_sources_check`), a refusal said; this process's own checked (`ZPF_PASTE_PLAN_SOURCE`: the frontend's answer, the archive a move out of it changes, or `ZPFM_ERR_CHANGED` for a used Cut or a changed archive, said in `ZPF_FRONTEND_TEXT_SOURCE_CHANGED`'s words); a move out of an archive asked first (`ZPF_PASTE_PLAN_MOVE_OUT`), then checked again; the run (`ZPF_PASTE_PLAN_RUN`, a Cut used once before it runs); the panel listed again after any result; and after a complete move the clipboard cleared, never a newer one (`ZPF_PASTE_PLAN_CLEAR`). Each box is titled "File clipboard". A drop's row (`"ZPF_DROP"`) is what upstream's CDropTarget::Drop does once `zpf_transfer_drop` has decided it, the plan made in the frontend's drop handler after it has read the drop's files (GTK reads them asynchronously): from the panel the drop goes to (on the window `zpf_transfer_drop_panel`'s), the folder it goes into as the frontend found it under the pointer (`argument`: a folder row's, a volume's, else the panel's), the drop's bits after the menu (`result`), and `ZPF_DROP_PLAN_OWN` for this process's own drag, its names with the panel it came from (`other`), else another program's paths. Its steps: the drop taken (`ZPF_DROP_PLAN_TAKE`, `ZPF_DROP_PLAN_MOVED` for a move the target made, never one the source deletes), the drop menu's Cancel taken and nothing more; for Add this process's own drag checked (`ZPF_DROP_PLAN_SOURCE`), its archive items exported (`ZPF_DROP_PLAN_STAGE`, "Can't create temp folder" said titled "7-Zip"; `ZPF_DROP_PLAN_EXPORT`), a cancelled or empty export removed (`ZPF_DROP_PLAN_DISCARD`), as one that ran out of memory, whose items ran out of memory as they were examined or whose written names could not be made, which ends the drop, then the drop taken and Add to Archive for the paths once the drop handler has returned (`ZPF_DROP_PLAN_ADD`, the drop's folder on disk, `ZPF_DROP_PLAN_OWN` for its own items on disk); "Confirm File Copy" into an archive's view; this process's own drag checked, Tree view's question for a move (`ZPF_DROP_PLAN_HIDDEN`, No moving the shown items of the panel it came from), the run (`ZPF_DROP_PLAN_RUN`, `ZPF_DROP_PLAN_MOVE`, `ZPF_DROP_PLAN_OWN` from its source), the panel listed again after any result and the drop taken after a complete one; a drop the plan does not take is refused. Each box is titled "Drag files". The end of this process's own drag (`"ZPF_DRAG_END"`) takes what the frontend tells of it in `flags` (`ZPF_DRAG_END_DROPPED`, `_PENDING` for an archive's items another program may still ask for, `_CLEAN`, `_LISTED`, `_SAME`) and clears the panel's marks (MARKS) after a drop that went through and listed nothing, as upstream's KillSelection. The external file's row (`"ZPF_EXTERNAL"`) is what upstream's OpenItemInArchive does once the program it handed a member to has ended (View, Edit and Open Outside of an archive's member, `launch/zpfm_external.h`), the plan made then: from the panel the item was opened from, the folder as the panel showed it (`argument`), the member's name and the copy's path (`items`), how long the program ran (`result`, -1 for an end not known) and `ZPF_EXTERNAL_PLAN_UNOPENED` when the desktop opener could not open the copy. Its steps: the notice (`ZPF_EXTERNAL_PLAN_NOTICE`, a dialog: `zpf_external_notice` decides it, the launcher's sentence first after a program that ended sooner, `ZPF_EXTERNAL_PLAN_SHOW_AGAIN` for its check box, its words the step's, its Keep Recovery the default and Cancel, its text given back when the check box was cleared, which hides the notice from now on, a failure to save that said); the copy read back (`ZPF_EXTERNAL_PLAN_CHECK`, its result the copy's state, a failure listed in its window then "The copy was kept: %1"); for a changed copy whether the view takes it back (`ZPF_EXTERNAL_PLAN_WRITABLE`, its result `ZPF_OPERATION_MUTATION_WRITABLE` or the reason), one that does not said first titled "Update archive" ("Cannot update file" with the copy, "Read-only", the folder and the reason, the copy kept); upstream's question, its Yes the default, No and Cancel removing the copy; the write-back (`ZPF_EXTERNAL_PLAN_WRITEBACK`, a failure listed after "Cannot update file" with the copy, the copy kept); the panel listed again after it, where it still shows that archive; and the copy removed (`ZPF_EXTERNAL_PLAN_REMOVE`), a failure said. Diff's form (`ZPF_EXTERNAL_PLAN_DIFF` in the input's flags), once the Diff tool has ended, takes the copies staged of the archive members it was handed, one or two (a file on disk is handed over as it is, and is not among them): Diff's notice, titled "External Diff files", naming the copies; each copy read back in turn, one that could not be kept and named while the others go on, but out of memory ending the plan with every copy kept; when one read back has changed, a dialog asking about them (`ZPF_EXTERNAL_PLAN_MODIFIED`, "Modified Diff files", Keep Recovery the default and Cancel, keeping every copy, and "Discard Changes"); nothing written back; and each copy read back removed in turn, a failure said and the others still removed. The levels a panel leaves have a maker of their own, since the plan takes the panel's route (`zpf_route_leave_plan`: the route, borrowed until the plan ends, and how many of its innermost levels go, `zpf_route_leaving`'s count or its depth as the panel closes): upstream's OpenParentArchiveFolder for each level, innermost first, for Up, a path, a panel closed and Exit alike. An unchanged level and the outer archive are left at once (`zpf_route_leave`); a changed nested level is asked about with upstream's question titled "Update archive", Yes and No only (`DIVERGENCES.md`), No leaving it discarded; after Yes the update into the level above (`ZPF_LEAVE_PLAN_UPDATE`, the level's index in `flags`, its result given back with why where its window did not say it); after a failed update a recovery item of the scratch store (`ZPF_LEAVE_PLAN_RECOVERY`, its folder given back, or why none was made; out of memory making it ends 7zpfm at the fatal exit), the copy kept there on the frontend's worker (`ZPF_LEAVE_PLAN_KEEP`, `zpf_operation_identity_keep_in` with progress and cancel, its new path given back) or where it is, an item it did not go into removed (`ZPF_LEAVE_PLAN_DISCARD`, a failure given back with its reason), and "Cannot update file" said with the copy kept and why, with why no recovery item was made or why the copy did not go into the one made (a cancel aside) and an item that could not be removed, or "The changes could not be kept" where none is (`ZPF_FRONTEND_TEXT_CHANGES_NOT_KEPT`). The dialogs' words are their steps' strings in the lookup's words, with no new text id: the titles "Rename", "Create Folder", "Create File", "name : Comment" (the item as the panel shows it) and "Link"; the captions "Name:", "Folder name:", "File Name:" and "&Comment:"; the defaults "New Folder" and "New File"; the 100 volumes' question's title "Confirm Splitting"; the clipboard's "File clipboard" and "Can't create temp folder". A step's items are `ZpfPlanStep`'s `items` and `count` (a changed layout before 1.0, no version bumped). A folder a plan does not act on is refused. Open keeps its own plan (`launch/zpfm_open_safety.h`). |
| Where a panel is | `navigation/zpfm_navigation.h`: a panel's route (`ZpfRoute`), as upstream's panel keeps its open archives: Enter, Up, Refresh and a path the user gives (typed, saved, history, startup) are each one route open (`zpf_route_open`), on the panel's worker with its callbacks; a path inside an archive the panel holds stays in it and opens its deepest folder, as upstream's BindToPath, and any other opens from the disk at the nearest folder (a folder that cannot be read gives way to the deepest folder above it all of whose parts can be read, as upstream binds the path a part at a time, and "." and ".." are taken as upstream takes them there). Folders History keeps the listings of the panels shown, as upstream's LoadFullPathAndShow, through the route (`zpf_route_visit`), which each panel tells of its listings and of being hidden or shown. Names are shown as they are; the identity syntax is the core's (`zpf_archive_name`). The nested levels a move leaves are asked about as the core plans them (`zpf_route_leaving`, `zpf_route_leave_plan`, `zpf_route_leave`) and released when the panel shows a route without them. The path box's list as it drops down (`zpf_route_address_list`), Documents' and Volumes' labels in the installed catalogue's words, Volumes' the word a panel's address shows there (`ZPF_FRONTEND_TEXT_VOLUMES`). Startup's own rule and failure wording. Auto Refresh's setting, read (`zpf_refresh_setting`) and saved when the View menu turns it on or off (`zpf_refresh_setting_save`). |
| What a listing keeps | `display/zpfm_display.h`: marks and focus by name across a refresh, the row at its place when the focused one has gone, and upstream's state after Up, Rename and Create (`zpf_display_save`, `_named`, `_change`, `_restore`); a listing with no state kept focuses its first row (`zpf_display_restore` with NULL). |
| A panel's words, keys and presses | `display/zpfm_display.h`: sizes, times and the status bar's parts as upstream's panel words them (`zpf_display_size`, `zpf_display_time` at the Time menu's level, the Time submenu's rows with the time now, `zpf_time_menu_text`, `zpf_display_status`: a selected sum past 2^64 is flagged); the list's keys and presses as upstream's list control takes them, with what the view shows (`zpf_display_key` with `ZpfListGeometry`, `zpf_display_press`), its selection band (`zpf_display_band`), a change the list makes to its own selection (`zpf_display_native`, upstream's OnItemChanged) and upstream's ".." row (`zpf_display_parent`, `zpf_display_parent_state`), and the free-space line in 7-Zip's units (`zpf_display_space_text`), the path it is for (`zpf_space_path`: the folder shown, an archive's file, the focused volume, read without the file system where the route changes) and where that path's space is read (`zpf_space_existing`: the nearest path at or above it that exists, which the system takes whole, read off the window's thread, since a hung mount blocks it); the status bar's words around `zpf_display_status`'s numbers (`zpf_display_status_text`: the count, Tree view's hidden items, a refresh's notice beside it and a warning in its place, and the operated items' size or "Unavailable"). |
| Focus and Select by Type | `display/zpfm_display.h`, `display/zpfm_selection_type.h`: preserve unrelated mark/focus state. |
| Recursive Flat view | `flat/zpfm_flat.h`: an ordinary context-owned folder with relative NAME identities. Preserve these identities during operations. |
| Explicit handler/parser open | `archive/zpfm_open.h`: selected ParseOpenTypes syntax such as `*`, `#`, `#:e` or a handler name; inspection must not fall back to automatic write routing. |
| Retained archive operations | `archive/zpfm_operation_identity.h`, `zpfm_operation_read.h`, `zpfm_operation_mutation.h`: use the workflow below. |
| Add/create/update archive | `archive/zpfm_archive.h`, `zpfm_compress_advanced.h`, `zpfm_compression_progress.h`: typed properties, source policy, update mode, volumes, advanced options and encoder counters. The archive path is read from the dialog's name as upstream reads it (`zpf_archive_final_path` in `naming/zpfm_naming.h`, for OK and, without the extension, where Browse starts): relative to the folder, the format's extension added to a name without a dot; an empty name is refused. Browse's filters and what a choice gives are upstream's (`zpf_compress_browse_filters`, `zpf_compress_browse_path`), and so are the folder and name an archive picked from the history or with Browse shows (`zpf_compress_path_parts`, upstream's SetArcPathFields: an absolute path's folder with one '/' after it and its name, another path whole as the name) and the summary beside Options (`zpf_compress_options_text`). `zpf_compress_info`'s flags hold the field rules the frontends follow: Compress and email (`ZPF_C_FLAG_EMAIL`, not saved) offers no volumes (`ZPF_C_VOLUMES` clear, the field emptied), Reenter password is compared only for a format that encrypts with Show Password off (`ZPF_C_REENTER`), and a format that cannot encrypt takes no password (`ZPF_C_ENCRYPT`). Missing folders on the way are made by the operation, and a folder in the archive's place is named ("There is a folder with the name of archive"). An existing archive is opened first as upstream's update opens it: as the chosen format, with the dialog's password (which also reads its encrypted data) or one asked for, and with its volumes; one that does not open or opens with errors is listed in upstream's words with its path, and a volume set or an archive with data after its end is refused ("Updating for multivolume archives is not implemented", "There is some data block after the end of the archive"). Each is left as it was; a wrong password is asked again, and the password that opens the archive also encrypts the items added. The dialog's policy is the presentation core's (`zpfm_compress.h`), the same for both frontends: OK's checks and questions in upstream's order (`zpf_compress_check`, worded by `zpf_compress_check_text`): the password rules (a ZIP password in printable ASCII, at most 99 characters with AES; not compared with its repetition while shown), an estimated memory over the limit refused, the archive path, volume sizes as upstream's ParseVolumeSizes reads them ("650M - CD" is 650M, "-" asks for no volumes; `zpf_archive_volume_split`) and a last volume under 100 KiB confirmed, then 7zpfm's own question, before Synchronize changes an existing archive. Delete files after compression is not asked about, as upstream; the run refuses it with a mode other than Add. An existing archive is updated without a question, as upstream (`ZPF_ARCHIVE_EXISTING_UPDATE`). The Options dialog is upstream's on the core's model (`zpfm_compress_advanced.h`): `zpf_compress_options` gives the choices, `zpf_compress_options_view` what is shown, enabled and checked for the format, `zpf_compress_options_edit` a click, `zpf_compress_set_options` the choices on OK, and `zpf_compress_advanced` what the run takes; the links and keeping access times are one choice for every format, the precision and times one per format, all remembered with the other choices. Links are followed as upstream's Add follows them (policy version 3), stored as links only with Store symbolic links for tar and wim; a link that leads nowhere or back into a folder it is reached through is left out and listed, and Delete files after compression deletes a followed link, never what it leads to. The remembered choices are upstream's own values (`zpf_compress_load`/`zpf_compress_save`, NCompression::CInfo), the archive name follows the format as upstream's SetArchiveName (`zpf_compress_archive_name`), the engine properties are projected by the core (`zpf_compress_properties_text`: the dialog's, with the thread count and memory limit only when chosen, then the Parameters words as upstream passes them, a method typed there taking the place of the dialog's method, dictionary and word size; values typed as upstream's SetProperties types them), and what a format offers comes from one table the run also checks (`ZPF_C_VOLUMES`, `zpf_compress_update_modes`, `zpf_archive_advanced_caps`): every format offers every update mode and volumes, as upstream, and what a format then writes is its handler's (gzip and bzip2 one item, xz at most one). Volumes are always new: an existing archive of the name is refused ("The file already exists"), as is an existing first volume. In Flat View an item of a folder below is added from there and stored as upstream's path mode names it: by its own name in relative mode, by its whole path in full and absolute modes; two items stored under one name are refused ("Duplicate filename on disk"). The path mode is offered for every format, as upstream offers it; gzip, bzip2 and xz keep the file's name whatever it is. An archive that is a link or another special file is not updated or replaced, and one that appears while the new one is being written is named and not changed. |
| Extraction | `extract/zpfm_extract_run.h`: path/collision policy; the collision question carries both files' paths, sizes and times; retained archive reads accept the same options. Absolute stored names remain confined beneath destination, except in absolute mode (`path_mode` 2), whose `outside` callback is asked before anything is written outside it. |
| Test and hash | Retained read APIs for archive views; `zpf_verify_text` (`checksum/zpfm_checksum.h`) and its progress variant for path-based filesystem selections. `archive/zpfm_test_progress.h` normalizes unpacked/packed counters. |
| Checksum files | `checksum/zpfm_checksum.h`: SHA-256 generation with atomic publication; checksum testing uses the linked hash handler. |
| Filesystem mutation/transfer/split/combine | `zpfm.h`: absolute paths, explicit replacement/move flags and partial-failure handling. `parts/zpfm_file_parts.h`: Split File and Combine Files checked in upstream's order by their plan (`commands/zpfm_command_plan.h`; their dialogs' titles and words from the core), each reason (an incorrect volume size, a file not found, a size the file does not exceed, no first part, one part, no data, an existing combined file) told before any progress window; a failure during the run names its volume, part or output file and the reason. `mutate/zpfm_mutate_path.h`: Rename, Create and Delete in a folder on disk; Delete is permanent, and the Trash is separate. Deleting a folder goes on past an item inside it that cannot be removed, as upstream's does: the rest is removed, and the folder stays with that item's reason. Rename never replaces: where the filesystem has no exclusive rename (exFAT on macOS, NFS or FUSE without `renameat2`), a file is linked to its new name and unlinked from the old one, and otherwise the new name is checked free just before the rename, which another process could take in between. `zpf_mutate_move` is that move alone, by two absolute paths, for an item a frontend staged itself (the Swift frontend's file promise): the new name is made as its bytes spell it, and nothing is replaced. `trash/zpfm_trash.h`: Move to Trash one item at a time, as the desktop operation upstream hands the selection to; an item that cannot be moved is asked about (Try Again, Skip, Cancel, a Skip for every later item), and nothing is deleted permanently instead. `transfer/zpfm_transfer_ask.h`: a copy or move into a filesystem folder, from another folder or from an archive view, asks the frontend about each file that meets an existing name (replace, skip, auto rename, cancel) with both files' sizes and times; folders merge, and a move that skipped a file keeps its sources. `transfer/zpfm_transfer_target.h`: the Copy and Move dialog's text read as upstream reads it (relative to the source, missing folders made, one item to a new name with `ZPFM_TRANSFER_TO_NAME`, an existing file replaced after asking, the other panel by the path it shows and a path below its folder inside its archive, which the run takes through that panel's view, typed archive paths, and a path in a nested archive's private copy refused), and how a drop is carried out (`zpf_transfer_drop_key`: the keys held, read as upstream's GetEffect_ForKeys; `zpf_transfer_drop`: upstream's effect from that key, the source's allowed effects and the volume; onto an archive a confirmed copy into its current folder; none over the panel this process's own drag came from, `ZpfDropRequest`'s `source_panel`, a changed layout before 1.0, no version bumped; `zpf_transfer_drop_panel`: the panel a drop on the window goes to, the focused one or during this process's drag the other one, upstream's TargetPanelIndex; what follows the decision is the drop's plan, `commands/zpfm_command_plan.h`). `transfer/zpfm_transfer_run.h`: one Copy or Move once its dialog was read, for F5, F6, Copy to Same, Move to Same, a paste and a drop (a typed archive opened with its password asked again, the entry point chosen, items an archive holds replaced without a question, files from another program by their paths in one run, and with `ZPFM_TRANSFER_OWN_NAMES` an archive's items each under its own name, without its folders, as another program receives a drag), the dialog's offer, information about the items (`zpf_transfer_info_text`), refusals and move-out question in upstream's words, and the checks of pasted or dropped paths. `trash/zpfm_trash.h` also gives whether Delete uses the Trash, its question and the permanent delete of a folder's items, one at a time, stopping at the first failure. |
| Symbolic/hard links | `link/zpfm_link.h`: explicit capability and kind; symbolic target text preserved, hard target must be regular. The Link dialog's proposal for the selected item (a link opened to change it: itself, its target, the target shown as it stands; otherwise the other panel's folder or the item's) and its fields as upstream takes them: a symbolic link already there takes the new target in place (a new link renamed over it), an empty one removes it, and missing folders are made (and removed again when the link is not made); a file or folder is never turned into a link, and a hard link never replaces and makes no folder. The name is checked to be a link just before the rename or the removal, so another process could put an item there in between, which would then be replaced or removed; in a sticky folder only the link's owner can. |
| Properties and provider metadata | `zpfm.h`, `metadata/zpfm_metadata.h`: owned property snapshot or retained live provider schema; expensive recursive scans are explicit and cancellable. A handle open on an archive another program then changes or removes goes on answering from the listing it retained, as Properties does (the panel keeps its rows, and sorts them, `zpf_view_sort`); a new handle, and `zpf_metadata_resort`, refuse with `ZPFM_ERR_CHANGED`, and no operation acts on such a listing (the command gate's reason 14). A column the provider names, past the standard ones, carries `ZPF_META_NAMED`: its name is shown as it is, any other caption translated. |
| Preferences and navigation history | `zpfm_settings.h`, `zpfm_layout.h`, `places/zpfm_places.h`: typed settings, scope/reset, columns and persistent navigation identities; `display/zpfm_view.h`: a panel's columns and sort per folder type, a change the store cannot save holding with the save's failure said apart (`*saved`), out of memory there ending 7zpfm at the frontend's fatal exit, and out of memory for the view, the folder's type, its columns or the type's record ending the process in `zpf_view_open` itself, whose `ZPFM_ERR_NO_MEM` is then the folder's sort's, sized by its items, a move refused; a favourite's or history entry's caption (`zpf_places_caption`, shortened as upstream's, Volumes and an entry that does not open in the lookup's words) and the Favorites menu's rows with their keys (`zpf_places_menu_row`). The Copy, Add and Extract dialogs' path histories in upstream's keys, order and limits (`zpf_history_load`, `zpf_history_save_copy`, `_archive`, `_extract`). `options/zpfm_options.h`: each option's key, type and default (`zpf_option`) and upstream's load rules (`zpf_option_number`); the panels' preferences in one read (`zpf_panel_options`), with the Time menu's choice applied until 7zpfm closes, saved or not (`zpf_time_format_choose`); the 7-Zip page's values in one read (`zpf_context_menu_options`), the Folders page's working folder as archive updates read it (`zpf_work_dir_options`), its list's rows and bits (`zpf_context_menu_row`, `commands/zpfm_command_gate.h`) and the 7-Zip submenu they shape (`zpf_sevenzip_menu` with `ZPF_SEVENZIP_CASCADED` and `ZPF_SEVENZIP_EXTENDED`, Shift's extended verbs); the System page's toggle as upstream's ChangeState (`zpf_association_toggle`), the rows a click or a key toggles (`zpf_association_choose`) and Apply's per-row outcome, every row tried and a failed one shown as it was (`zpf_association_apply`); the dialog's pages in upstream's order, each control's label, settings key and type, the keys saved together and the dictionary limit's default and least, and which pages do their own work after the commit (`zpf_options_layout_row`, `port/specs/options_layout.inc`); a page's changes saved in key order, stopping at the first failure (`zpf_settings_commit`) and its words (`zpf_settings_failure_text`); the dictionary limit's range and RAM label (`zpf_memory_limit_field`). |
| Dialog drafts | `archive/zpfm_compress.h`, `extract/zpfm_extract.h`, `replace/zpfm_replace.h`, `progress/zpfm_progress.h`: model choices/state; they do not launch or terminate workers. The Extract dialog's path modes are upstream's three, with their names (`zpf_extract_choice`): "Full pathnames", "No pathnames" and "Absolute pathnames", which is not saved. A cancel needs no message (`zpf_progress_result_needs_message`); an operation that stopped at a failure closes with it (`ZPFM_UPDATE_ERROR` naming nothing, `zpfm.h`), and its window ends with that reason as its last row, where upstream's ends with a message box; the progress window closes once finished with nothing listed, or after a confirmed cancel even with messages (`zpf_progress_closes`), as upstream's does. Its buttons are upstream's, from the model and the operation's scheduling (`zpf_progress_buttons`): Background or Foreground, Pause or Continue, Cancel or Close, each one's words, whether it is enabled and shown and which is the default, and the question Cancel asks ("Are you sure you want to cancel?", Yes, No, Cancel), the operation held while it asks. A list of names and values as upstream's ListViewDialog copies it (Properties, a hash's "Checksum information"), a hash's report split at its last tab, and a Test's summary title, "Testing" on disk and "7-Zip" in an archive (`zpf_rows_copy_text`). Each operation's title, in upstream's words, and which rows its window shows (`zpf_operation_title_text` with `ZPF_OPERATION_*` and `ZPF_OPERATION_ROWS_COMPRESSION`: Split, Combine, a hash of files on disk and Generate show no compressed size or ratio, as upstream's ShowCompressionInfo; Generate's rows, shown before, follow 7zG's HashCalcGUI, which upstream runs it in). `ZPF_OPERATION_EXTERNAL` (a member's copy for a program, titled as its boxes, `ZPF_EXTERNAL_TEXT_TITLE`) and `ZPF_OPERATION_COMMENT` (upstream's `IDS_COMMENT`) follow `ZPF_OPERATION_RENAME`, so that the earlier operations keep their numbers. |
| Translation | `text/zpfm_text.h`: synchronous application-template lookup, NULL English fallback; literal filenames and provider values are not translation keys. A text function (one that words something through a `ZpfTextLookup`, or the `_text` variant of a run that translates its reports) is declared in the header of the feature it words, as `archive/zpfm_compress.h` declares `zpf_compress_check_text` and `progress/zpfm_progress.h` `zpf_operation_event_text`. What they share (the lookup, the buffer convention, a system error's words), the text of the root interface's own features (context messages, properties, benchmark, settings, command state, results) and the text feature's own (Help, names at the operating system's edge) are declared in `text/zpfm_text.h`. `text/zpfm_language.h`: the TS catalogue reader every frontend uses, the language loaded as upstream's LangUtils chooses it (the saved one, else the system's) and the Language page's list as its LangPage makes it, with upstream's "Error in Lang file" for a catalogue that does not load and each entry's line counted against the English template (`zpf_language_list_info`). Text the core composes without a lookup of its own (upstream's messages for extraction, copies and archive updates, the system's reasons inside them, units) uses the catalogue the frontend installs once at startup with `zpf_language_install`; a catalogue never changes once read, so any thread may use it. `zpf_system_error_text` gives a system error (an errno value) in a lookup's words, the common ones worded for translation. `zpf_help_text` gives the built-in Help's shared paragraphs (the guide F1 shows, Add, Extract, Options, Benchmark, the Add dialog's Options and Delete Temporary Files). `zpf_frontend_text` gives a sentence both frontends show by its id (`ZPF_FRONTEND_TEXT_*`: the panels' sentences around the core's failures, "Cannot open %1: %2" among them, the refresh's and the watch's, which name the platform's Refresh key; the operations' sentences, the Trash question's words, the title "7-Zip" of upstream's message boxes, Add's and Extract's notes, and Add's Linux and format tips; then, from 41, the Auto Refresh setting's sentence, which names the Refresh key too, the word "Volumes" a panel's address shows for the volumes, the sentence for an archive view kept without an operation identity, and `ZPF_FRONTEND_TEXT_SOURCE_CHANGED`, "Source changed or Cut was already consumed. Select the source again.", for a Cut already pasted or an archive changed since the view its items were cut, copied or dragged from opened), its two values filled in one pass, a folder's reason after its words; where each is shown is the frontend's. |
| The command line | `launch/zpfm_cli.h`: the product's command line as every frontend reads it (`zpf_cli_parse`: the file manager with a path to open, `--help`, `--version`, `--reset-settings`, `--desktop-action`, Dolphin menu install/remove; a frontend's own options through a callback), its words (`zpf_cli_text`, `zpf_cli_usage_text`) and a file manager's selection for a desktop action (`zpf_cli_desktop_selection`: local files, folders and links, none twice but in Add's; items of several folders, and Add's one named twice, go to the action's plan as upstream's shell extension hands them on, `ZPF_CLI_SELECTION_ITEMS`, each as `zpf_cli_desktop_item` cleans its path; a named pipe, device or socket is refused for Open, Extract and Test, `ZPF_CLI_SELECTION_SPECIAL`, and left to Add, which lists it and leaves it out), with the archive types and actions the desktop is offered (`zpf_desktop_archive_type`, `_extension`, `_type_for`, and macOS's type identifier and kind, `_uti`, `_disk`). |
| Taskbar and Dock progress | `display/zpfm_taskbar.h`: one lease per operation window; the newest shows its bar, paused or after errors, as upstream's taskbar shows them, and ending it brings back the one before. |
| The shared Linux layer | `linux/` (the Linux build only), for every Linux frontend: `zpfm_linux_trash.h` the freedesktop Trash (`zpf_trash_move`: the item's folders walked never through a link, the home Trash or the mount's, the record made before the move, never replacing, on a filesystem without an exclusive rename as Rename moves an item; each failure in its own words); `zpfm_linux_process.h` another program started and watched (`posix_spawn`, no shell, `zpf_process_start_with` adding to its environment, such as the display's token that lets it come to the front, a pidfd for the toolkit's loop, its first 4 KiB of error output kept) and mail through `xdg-email`; `zpfm_linux_desktop.h` the Desktop Entry, icons, the System page's rows and defaults (`zpf_desktop_rows`, `zpf_desktop_set_defaults`: the shared MIME database's types, xdg-mime for a default, a clear taken out of the user's mimeapps.list, every change tried and each one's result given, 7zpfm's own types declared in the user's MIME database) and Dolphin's service menus as the 7-Zip page sets them (`zpf_desktop_menu_install`, `_installed`, `_remove`), the executable and archive MIME types, and the system's display, user and memory; `zpfm_linux_dnd.h` files on the clipboard and in drags (`text/uri-list`, KDE's and GNOME's cut markers) and KDE's Ark drag protocol. Each toolkit keeps its own D-Bus binding and event loop; the user's languages from the environment are `zpf_system_languages` (`text/zpfm_language.h`). |
| Worker scheduling and large pages | `schedule/zpfm_schedule.h`, `memory/zpfm_large_pages.h`: report actual host behavior; background scheduling is not I/O priority, allocation attempts are not proof of large-page success. |
| Benchmark | `zpfm.h`: start/poll/stop an owned worker; close joins it. A run that fails on a decoding mismatch (unstable hardware) is `ZPFM_ERR_DATA`; `zpf_benchmark_error_text` (`text/zpfm_text.h`) gives upstream's "ERROR: Decoding error" or "ERROR: " and the reason, shown in a message box and on the dialog. The dialog's dictionary, thread and pass lists (`zpf_benchmark_choice`), its sizes and memory line (`zpf_benchmark_size_text`, `zpf_benchmark_usage_text`) and the rest of its labels are upstream's: the threads the process may use with the system's and the mask when it may use fewer (`zpf_benchmark_threads_text`), the system and the CPU's features (`ZpfmBenchInfo.system`), the cells' sizes and ratings (`zpf_benchmark_data_size_text`, `zpf_benchmark_rating_text`), the elapsed time with milliseconds once a run has ended (`zpf_benchmark_elapsed_text`), the status line while a run stops (`zpf_benchmark_status_text`) and the log; the Total Rating once every pass has finished. The run's states are upstream's dialog's, the core's for every frontend (`zpf_benchmark_control`, `text/zpfm_text.h`): the window keeps a `ZpfBenchControl` and gives it each event (Restart or a changed choice, Stop, closing, its 100 ms timer, a box closed, a run started) with the run as just polled; the controller says whether to stop or start the run, clear or show the results, enable Stop, show a box or close, and `zpf_benchmark_control_text` words the status line: what it says while a run stops, a failed or refused run, and "Cannot start benchmark: %1" and "Cannot read benchmark: %1". A poll that runs out of memory while a run goes on ends that run as out of memory, a pending restart dropped. |
| External open/view/edit and Diff | `launch/zpfm_open_safety.h`: the open plan (`zpf_open_plan`, `zpf_open_next`: several items with Open hand files to another program and enter only the first folder, as upstream; Open Inside never checks the name; the parent row ".." goes up, `ZPF_OPEN_STEP_UP`, under Open while it is selected and under Open Inside while it is focused; View and Edit, `ZPFM_OPEN_VIEW` and `ZPFM_OPEN_EDIT`, as upstream's EditItem: View counts first the totals of the folders among the operated items, whatever is focused, and opens nothing once it has counted any or the count failed, `ZPF_OPEN_STEP_TOTALS` with `zpf_metadata_scan_operated`; then a file alone is handed over) and what an open that failed says (`zpf_open_failure_text`, once, for every frontend), the safety decision for what a path leads to (a link's target) and its prompts' words. `launch/zpfm_external.h`: an archive member is staged as its leaf into a recovery item (a document without execute bits, always readable by its owner; folders, links and special files refused), read back after use, written back after upstream's question as it is then (through the write-back's own single copy, refused when the copy changes while copied; the member keeps its mode, a document's execute bits coming back), and removed exactly, its folder only when empty; a failed stage, a declined open and a program that does not start leave no copy. When the external-file notice shows (`zpf_external_notice`: hidden, a program that ran 2 s or more stands for the user's answer), its words, and the opener's failure words, and why a view cannot take a copy back (`zpf_external_reason_text`). Configured commands (`zpf_command_split`: the program as upstream's SplitCmdLineSmart reads it; `zpf_command_program`, which takes a program that is not an executable regular file, through links, as one not found, a changed meaning, so that View, Edit and Diff say it as one not found; `zpf_command_read` with the platform default; the Editor page's "...": where its chooser starts, `zpf_command_browse_start`, and the command a chosen path makes, `zpf_command_browse_chosen`) and Diff's pair (`zpf_diff_pair`). The frontend owns argv, the process and its exit, and the questions between steps. |
| Scratch store and Delete Temporary Files | `scratch/zpfm_scratch.h`: the private store exports, mail attachments and recovery copies are kept in, in a base folder the platform gives (its missing folders made, resolved through links: a symlinked home works); the core opens nothing below it through a link. Each process opens a session, leased with flock while it is open; a failed open is not kept, so the next use tries again. Items are made and discarded by the session that made them, only while each is still the folder made. Delete Temporary Files' list (`zpf_scratch_list_*`) shows the store one folder at a time, by a path relative to it, as upstream's BrowseDialog2 lists the temporary folder: its columns, counts, sort, Properties and Delete questions, each row with a state (running, ended, exports, mail, recovery, unknown, unsafe), and the rows a listing selects and focuses, as upstream's Reload (`zpf_scratch_list_focus`): the rows named and the one named focused, the names of the rows selected and focused when the folder is read again (Refresh, a sort, after Delete) and the folder left going up; with no row focused the first is, selected too when no name was given (entering a folder). Delete refuses a selection holding a running session's, unknown or unsafe item before asking, flags mail attachments and recovery copies for a second confirmation, and removes the rows in order, each only while it is what was listed and its session has ended and holds only 7zpfm's data, stopping at the first that fails; it holds few descriptors at any depth, never crosses a device, gives owned folders owner rwx back to empty them, and words each failure with its path and reason. The freedesktop Trash opens its data folder by the same base rule (`zpf_scratch_base_open`). |

### Retain archive authority across asynchronous work

1. Capture `ZpfOperationIdentity` from the displayed archive folder. It retains
   the original source set, chosen handler, member/parent chain and Flat view,
   and the password the archive level was opened with, as upstream's folder
   link keeps it: every copy shares it, and its reopen and every operation on
   it answer with it before asking (one asked while an item is opened is kept
   too). It captures no callbacks. Filesystem folders refuse capture.
2. Copy selected NAME values from that exact view. NULL items/count zero means
   all for retained extraction; otherwise supply a positive count. Flat names
   are relative operation identities, not just displayed basenames.
3. Use `zpf_operation_read_extract`,
   `zpf_operation_read_verify` (or its text/progress variant), or
   `zpf_operation_read_enter`. Nested entry returns a separately owned identity.
   The core validates sources and stages selected data. Verification reports are
   held until successful final validation. `zpf_operation_read_extract` returns
   once the copy is on disk; `zpf_operation_read_extract_scratch` does not wait
   for that, for a copy that can be made again from the archive (Open, View and
   Edit hand one to another program).
4. For writes, call `zpf_operation_mutation_probe`. A successful probe can return zero capabilities
   with a specific refusal reason. Check the requested bit from this **view's**
   probe, including every retained parent, before enabling the operation. What
   can change follows the handler, as upstream's `CAgent::CanUpdate` asks its
   format: a handler that writes archives with named items (7z, zip, tar, wim)
   allows everything; a single-stream one (gzip, bzip2, xz, zstd) holds one item
   named after the archive, allows its writeback (and, for gzip, which stores
   the name, a rename) and gives `ZPF_OPERATION_MUTATION_SINGLE_STREAM` as the
   reason for the rest. A folder link on the way to the archive is followed,
   and the change is published to the file it resolved to while every link and
   folder is as captured; an archive that is itself a link is not replaced.
5. Invoke the corresponding delete/rename/writeback/comment/create-folder/transfer
   operation. ZIP Comment edits member metadata, not the global archive comment.
   Create Folder takes a literal confined relative path; Rename takes a leaf.
   On successful mutation the old identity is invalid: reopen and recapture.
   A nested archive (an identity from `zpf_operation_read_enter`) is a private
   copy of its member, as upstream's temp file. A panel showing it calls
   `zpf_operation_identity_hold`; a change inside a held level then replaces
   only that copy. Recapture the level from `zpf_operation_identity_current`,
   never by entering its member again. `zpf_operation_identity_modified` says
   the copy differs from its member. When the panel leaves a modified level,
   ask upstream's question ("File '{0}' was modified. Do you want to update it
   in the archive?"); Yes calls `zpf_operation_mutation_update_parent`, which
   writes the copy into its parent (the outer file, or the parent level's copy,
   which is then modified in turn). Then call `zpf_operation_identity_release`,
   with discard=1 when a modified level was not updated, so no later change to
   it (a delayed editor save, for example) is written. After a failed update,
   `zpf_operation_identity_keep_in`, on a worker (onto another filesystem it
   copies the whole archive, with progress and cancel), moves the copy into a
   recovery item of the scratch store, where Delete Temporary Files lists it,
   and names it for "Cannot update file"; when the store cannot take it,
   `zpf_operation_identity_keep` leaves it where it is. A change to a level nobody holds (a typed
   destination, or one a panel has left) is written up through its parents at
   once. A move into or out of a nested level is refused unless both ends are
   in that level.
6. Free each identity after its worker and callbacks finish. Do not use private
   extraction paths as source authority or silently recapture a replaced archive.

Same-outer-archive moves share one staged commit. Different endpoints finish the
destination before deleting the source. A successful capability probe is not a
lock against a concurrent external writer. External editing retains recovery
files until document closure and explicit writeback consent; suppressing the
lifetime notice keeps recovery data and skips writeback.

### Build an archive from a dialog draft

Open the compression model with the declared version and host CPU/RAM inputs.
Apply `zpf_compress_set_single_file` **before** saved preferences: multiple inputs
or a directory hide the single-stream gzip/bzip2/xz formats. Resolve saved format
names against the current list instead of retaining old indices.

Copy model choices into `ZpfArchiveOptions` and typed properties. Split the
Parameters text through `zpf_compress_parameters`, as upstream's dialog splits
it; callbacks borrow emitted text, so copy it into storage alive through
execution. The words reach the handler as properties only: nothing runs a shell
or takes command switches, and the handler refuses what it does not take. Advanced flags use a version/size-tagged
`ZpfArchiveAdvanced`. Discover progress support before calling
`zpf_archive_run_advanced_progress`. Unknown progress counters are -1; encoder
input/output exclude container headers and differ from completed-byte progress.

Policy version 2 follows links as upstream's Add does (a link stands for what it
leads to; one that leads nowhere or back into a folder it is reached through is
left out and reported, `ZPFM_ERR_LINK_BACK` for one that leads back and
`ZPFM_ERR_LINK_LOOP` for a chain the system refuses), or with
`store_symbolic_links` stores them as links (7z, zip, tar, wim); the original entry
point and policy version 1 retain strict behavior. Skipped links and unreadable
inputs produce explicit omission events/results. Source deletion is opt-in, after commit and
content verification; a committed archive can coexist with retained sources after
an error. Volume commits are not one crash-atomic transaction. Never claim RAR
or Zstandard creation: the linked format capabilities govern available encoders.

### Preferences without implicit writes

Typed settings distinguish missing (`NOT_FOUND`), malformed (`DATA`), false and
true. Read defaults in the consumer without writing them. As upstream keeps each
registry value it can read, a line of the store that cannot be read is left out
and the rest is used; the next write drops it. A store that cannot be read at
all refuses every read and write with the reason (`ACCESS`, `TOO_MANY_FILES`,
`NO_MEM`, `READ`, ...), so it is never overwritten, and is read again at the next
call: a failure that passes does not disable settings for the session. One
that another version wrote gives `DATA` for every value and write for the rest
of the process. A write that fails gives its reason (`ACCESS`, `NO_SPACE`,
`TOO_LARGE`, ...). The viewer and editor commands and the window layout, which
fall back to their defaults, take a store that cannot be read as `DATA`.
`zpf_settings_store_warning_text` gives the
warning both frontends show once at startup in either case, naming the file. Strings, blobs, value
names and list items are copied into the caller's buffer; UTF-8 list helpers
encode the documented UTF-16LE list storage. The
portable store commits explicitly through a private temporary sibling and atomic
rename; failed commits retain the previous in-process snapshot. This is not a
multi-process merge or power-loss durability guarantee.

Require SETTINGS_RESET for scope/reset. LOCAL/SHARED scopes classify keys; ALL is
reset-only. Unknown keys are local. Native preference encodings are not arbitrary
registry byte imports. `zpf_places_save` stores the path a panel shows (`ZPF_ROUTE_PATH`),
as upstream's bookmarks and history do, never a nested level's private copy; an
entry an earlier build saved as a `zpfm:place:` route opens nothing. A bookmark
is written at once; Folders History is kept in memory, as upstream's, read once,
changed by each visit and by its window's OK, and written at Exit
(`zpf_places_history_save`), which writes nothing for a list unchanged since it
was read.

## Path entry points and verification

The root and the path-based extraction and archive APIs serve filesystem
selections (Extract of archives on disk, copies on disk, Add), but must not
replace retained identities when acting on parser, Flat or nested archive views.
Production consumers combine the root APIs with the static extensions. A root
command-state result alone does not authorize a retained archive mutation.

The engine and each frontend are linked into one executable per platform and
compile against the same headers, so the boundary needs no binary compatibility
across builds. The headers are written for C11 and C++17, and Swift imports the
same C view from the same canonical declarations.
