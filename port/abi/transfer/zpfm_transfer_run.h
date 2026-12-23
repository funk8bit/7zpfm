#ifndef ZPFM_TRANSFER_RUN_H
#define ZPFM_TRANSFER_RUN_H
#include "../archive/zpfm_operation_identity.h"
#include "../text/zpfm_text.h"
#include "zpfm_transfer_ask.h"
#include "zpfm_transfer_target.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal static flat-C component; the dynamic ABI is unchanged. */
/* A Copy or Move once its dialog was read, as upstream's file manager carries
   it out (App.cpp OnCopy, PanelCopy.cpp, PanelDrag.cpp), for F5, F6, Copy to
   Same, a paste and a drop in every frontend.
   - source is the archive view the items are in, or NULL for a folder on
     disk: directory is then that folder (absolute) and the items' names are
     relative to it; a directory at or inside an archive file (a view with no
     identity, as an engine loaded as a library opens it) is opened as that
     archive's folder. With directory NULL as well (files pasted or dropped from
     another program) the items are absolute paths (zpf_transfer_sources_check),
     each copied under its own name.
   - destination is the archive view to copy into (the other panel's), or
     NULL. With it, an OTHER_PANEL path below the folder that view shows
     (zpf_transfer_target) is a folder there, or an archive inside it,
     entered from the view, which keeps its level: an archive inside an
     archive a panel holds changes only in that level, which asks as it is
     left, and refuses a move into it; other path text is not read. Without
     it, path is, by kind (zpf_transfer_target): FOLDER the folder,
     made with its missing parents; NAME the one item's new path, its folder
     made; OTHER_PANEL the other panel's folder on disk (or inside an
     archive, by its path, for a view with no identity); ARCHIVE a typed path
     at or inside an archive file, opened here: the file, then each folder or
     archive below it, the password asked for as zpf_password_run asks.
     A path in a nested archive's private copy is refused and listed, not
     supported; nothing is copied.
   - flags: ZPFM_TRANSFER_MOVE, and ZPFM_TRANSFER_REPLACE to replace what
     is there without asking.
   The run:
   - refuses a destination archive that cannot take items, listing why
     (ZPFM_UPDATE_MESSAGE, zpf_operation_mutation_reason_text's words), and an
     archive path that does not open, listing it as a start path's failure is
     shown (zpf_navigation_failure): nothing after a declined password,
     upstream's words for a wrong password or a file that is not an archive,
     else the path and the reason;
   - between folders asks about each file that meets a file (zpf_transfer_ask;
     a NULL ask refuses a clash with ZPFM_ERR_EXISTS); out of an archive into
     a folder asks as upstream's extraction asks (zpf_operation_transfer_ask),
     the folder taken as Extract takes it (folders that exist through links);
     into an archive replaces the items of the same names without a question,
     as upstream's Add action;
   - puts the items of a folder on disk under their own names, a Flat View
     item's (its name holds '/') too, as upstream; an archive's Flat View items
     keep their relative paths, also as upstream;
   - with absolute paths, or such items, copies into a folder one parent folder at a time,
     a move copying the later groups once an earlier one kept its sources
     (ZPFM_COMPLETED_SOURCES_RETAINED), and into an archive in one update.
   callbacks are one progress window's (read: progress, Cancel, password;
   event: what it lists). ask runs on this thread, never after Cancel.
   Returns the result: ZPFM_OK, a ZPFM_COMPLETED_* omission or a failure; a
   source or destination folder that has gone is ZPFM_ERR_NOT_FOUND. */
typedef struct ZpfTransferRun {
  int64_t struct_size;
  const ZpfOperationIdentity *source;
  const char *directory;
  const char *const *items;
  int64_t count;
  const ZpfOperationIdentity *destination;
  const char *path;
  int64_t kind;
  int64_t flags;
} ZpfTransferRun;
int64_t zpf_transfer_run(const ZpfTransferRun *run, const ZpfmUpdateCallbacks *callbacks, ZpfTransferAskFn ask,
    void *user);
/* The destination the Copy and Move dialog offers (App.cpp OnCopy): for Copy
   to Same (item not NULL) the item's own name (a Flat View item's without its
   folder, so the copy goes into the panel's folder, as upstream's); with another
   panel (other not NULL) its folder with a trailing '/', or nothing when it
   shows no folder on disk (Volumes); with one panel the panel's folder reduced
   to the nearest folder that exists (zpf_transfer_target_offer). Returns the
   bytes needed, including the NUL, or ZPFM_ERR_INVALID_ARG. */
int64_t zpf_transfer_offer(const char *folder, const char *other, const char *item, char *out, int64_t capacity);
/* What the dialog says, before anything runs, about a destination the
   transfer cannot take, in upstream's words: ITSELF "Cannot copy files onto
   itself"; INSIDE "Cannot copy folder onto itself : <path>" ("Cannot move
   ..." for a move; upstream swaps the two); UNSUPPORTED "Operation is not
   supported."; FOLDER or NAME whose folder could not be made (made, the
   result of zpf_transfer_target_make) that folder, ending in '/', and the
   reason (for NAME the folder of the item's new path). Empty (1 byte)
   for a destination the transfer takes. Buffer convention as zpfm_text.h. */
int64_t zpf_transfer_refusal_text(int64_t kind, int64_t move, const char *path, int64_t made, ZpfTextLookup,
    void *, char *, int64_t);
/* The dialog's information about the items it acts on (items: count indices
   of the folder's listing), as upstream's GetItemsInfoString words it:
   "Folders: N" and "Files: N", each when there are any, followed by
   "    ( <size> bytes )" when every one's size is known; "Size: <total>
   bytes" when both sums are known and not zero; a blank line; shown, the
   panel's folder as it shows it, ending in '/'; then the first five items'
   names (a Flat View item's path below the folder), each on a line of its own
   after two spaces, a folder's with a trailing '/', and "  ..." when there
   are more. Numbers in groups of three digits. Buffer convention as
   zpfm_text.h. */
int64_t zpf_transfer_info_text(ZpfmFolder *folder, const int64_t *items, int64_t count, const char *shown,
    ZpfTextLookup, void *, char *, int64_t);
/* The question before a move out of an archive (DIVERGENCES.md "Moving out of
   an archive"), asked when the source is an archive view: part 0 its title,
   part 1 its text, naming count and the archive file that changes (source's,
   or archive for a view with no identity, as an engine loaded as a library
   opens it). Empty (1 byte) when nothing is asked: a copy, or a source on
   disk (source and archive NULL). */
int64_t zpf_transfer_move_out_text(const ZpfOperationIdentity *source, const char *archive, int64_t move,
    int64_t count, int64_t part, ZpfTextLookup, void *, char *, int64_t);
/* Files pasted or dropped from another program, checked before anything is
   copied: each an absolute path with no "." or ".." component (never cleaned:
   "a/link/../b" names what the kernel finds) and not ending in '/' ("/" is
   refused), not given twice, no two with one name, and no folder with
   another path inside it. A path that has gone, and a special file (FIFO,
   device, socket), are kept: the copy lists each, and leaves the special
   file out. ZPF_SOURCES_SPECIAL is no longer returned (kept for its
   words). A path that cannot be examined gives
   the system's reason (*error, an errno value). Returns ZPF_SOURCES_OK or the
   first reason, *index naming the path (and *error, both may be NULL);
   ZPFM_ERR_INVALID_ARG for missing arguments, ZPFM_ERR_NO_MEM when memory
   runs out. */
#define ZPF_SOURCES_OK INT64_C(0)
#define ZPF_SOURCES_INVALID INT64_C(1)
#define ZPF_SOURCES_SPECIAL INT64_C(2)
#define ZPF_SOURCES_DUPLICATE INT64_C(3)
#define ZPF_SOURCES_SAME_NAME INT64_C(4)
#define ZPF_SOURCES_OVERLAP INT64_C(5)
#define ZPF_SOURCES_UNREADABLE INT64_C(6)
int64_t zpf_transfer_sources_check(const char *const *paths, int64_t count, int64_t *index, int64_t *error);
/* A failed check's words: the path, then the reason on the next line. */
int64_t zpf_transfer_sources_text(int64_t reason, const char *path, int64_t error, ZpfTextLookup, void *, char *,
    int64_t);
/* 1 when every path is on the filesystem that holds destination (the same
   device), as upstream's IsItSameDrive; 0 otherwise, or when one cannot be
   examined. */
int64_t zpf_transfer_same_volume(const char *const *paths, int64_t count, const char *destination);
/* Upstream's question before a drop copies into an archive (PanelDrag.cpp):
   part 0 "Confirm File Copy", part 1 "Copy to:", the archive folder with its
   trailing '/' and "Are you sure you want to copy files to archive ?", on
   three lines. */
int64_t zpf_transfer_drop_text(const char *folder, int64_t part, ZpfTextLookup, void *, char *, int64_t);
/* Whether archive items are extracted before a drag starts (Options' "Extract
   archive files before dragging", FM/ArchiveDragCompatibility): 1 when set,
   0 when not or when it cannot be read. */
int64_t zpf_archive_drag_compatibility(void);
#ifdef __cplusplus
}
#endif
#endif
