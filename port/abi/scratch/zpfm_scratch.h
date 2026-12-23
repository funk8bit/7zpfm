#ifndef ZPFM_SCRATCH_H
#define ZPFM_SCRATCH_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* The managed scratch store both frontends keep their temporary files in:
   exports for the clipboard and drags, mail attachments and recovery copies
   of documents opened outside. The store is the folder leaf in a base folder
   the platform gives (Linux: the cache location; macOS: TMPDIR). Each running
   7zpfm has a session folder in it, leased with flock for as long as the
   session is open; in it a folder per category, and in each an item folder
   per use: <base>/<leaf>/session-<name>/<category>/item-<name>.

   The base is the user's own configuration: its missing folders are made
   (0700) through any links, and it is resolved. From there the store and
   everything in it is opened without following links, and must be owned by
   the user and not writable by group or others. Paths given back use the
   resolved spelling. Nothing is removed without a call below; removal never
   follows a link, never crosses into another device, gives owned folders
   owner rwx back to empty them, and goes on past an item it cannot remove.

   Every function returns ZPFM_OK or an engine result. A failure also gives
   message (when non-NULL): what failed, in the lookup's words, "<reason> :
   <folder>", empty when it does not fit cap; out of memory and an invalid argument
   give an empty message, for the result's own words. Path buffers must hold the whole path
   (PATH_MAX + 1 is enough); a path that does not fit is ZPFM_ERR_NAME_TOO_LONG
   and makes nothing. A session is used from one thread at a time. */
#define ZPF_SCRATCH_ABI_VERSION INT64_C(1)
/* Categories. */
#define ZPF_SCRATCH_EXPORTS INT64_C(1)
#define ZPF_SCRATCH_MAIL INT64_C(2)
#define ZPF_SCRATCH_RECOVERY INT64_C(3)
typedef struct ZpfScratch ZpfScratch;
int64_t zpf_scratch_abi_version(void);
/* Opens the base folder by the rule above (making its missing folders when
   create is nonzero) and gives its descriptor (O_CLOEXEC, the caller's to
   close) and resolved path. Other private folders kept in a base (the
   freedesktop Trash) use it too. */
int64_t zpf_scratch_base_open(const char *base, int64_t create, int *fd, char *resolved, int64_t cap,
                              ZpfTextLookup lookup, void *user, char *message, int64_t mcap);
/* Opens the store <base>/<leaf> (made when missing) and a new session in it,
   leased until zpf_scratch_close. Nothing is kept after a failure: open again
   on the next use. */
int64_t zpf_scratch_open(const char *base, const char *leaf, ZpfScratch **session, ZpfTextLookup lookup,
                         void *user, char *message, int64_t mcap);
/* Ends the lease. The session's folders stay, for Delete Temporary Files. */
void zpf_scratch_close(ZpfScratch *session);
/* The session's store folder, resolved. Buffer convention of zpfm_text.h. */
int64_t zpf_scratch_root(const ZpfScratch *session, char *path, int64_t cap);
/* Makes a new empty item folder of category (0700) and gives its path. */
int64_t zpf_scratch_item(ZpfScratch *session, int64_t category, char *path, int64_t cap, ZpfTextLookup lookup,
                         void *user, char *message, int64_t mcap);
/* Removes an item folder this session made, with everything in it: an
   export that was never published, an attachment that was never handed out.
   An item that is no longer the folder that was made is left
   (ZPFM_ERR_CHANGED). */
int64_t zpf_scratch_discard(ZpfScratch *session, const char *path, ZpfTextLookup lookup, void *user,
                            char *message, int64_t mcap);
/* The scenario adapters' seam, empty in the application: from then on, as a
   store that takes no more changes, each item folder made is left without
   its owner's write permission, so that nothing goes into it, and
   zpf_scratch_discard removes nothing and fails with error, an errno, as the
   system's refusal would; 0 ends it. */
void zpf_scratch_item_fault(int64_t error);

/* Delete Temporary Files' list, as upstream's BrowseDialog2 lists the
   temporary folder (DIVERGENCES.md): the store <base>/<leaf>, one folder at a
   time, named by its path relative to the store ("" the store itself,
   "session-x/recovery/item-y" an item). A listing opens the store, a session
   and a category as private folders (above), anything below them without
   following a link, and all of it on the store's device; it holds no
   descriptor once it returns, only identities, which each later call checks
   again. A store that does not exist lists as empty. The listed folder is
   used from one thread at a time.

   Each row has a state. The store's own level lists sessions (running,
   ended, or unsafe) and any other name (unknown data); a session lists its
   categories; everything below takes its category's state. */
#define ZPF_SCRATCH_STATE_ACTIVE INT64_C(1)   /* a running session's: Delete refuses it */
#define ZPF_SCRATCH_STATE_EXPORTS INT64_C(2)  /* exports of an ended session */
#define ZPF_SCRATCH_STATE_MAIL INT64_C(3)     /* mail attachments: the second confirmation */
#define ZPF_SCRATCH_STATE_RECOVERY INT64_C(4) /* recovery copies: the second confirmation */
#define ZPF_SCRATCH_STATE_UNKNOWN INT64_C(5)  /* not 7zpfm's: Delete refuses it */
#define ZPF_SCRATCH_STATE_UNSAFE INT64_C(6)   /* a link, another owner, another device, unreadable: refused */
#define ZPF_SCRATCH_STATE_ENDED INT64_C(7)    /* an ended session */
typedef struct ZpfScratchList ZpfScratchList;
/* The columns, upstream's six and the state. */
#define ZPF_SCRATCH_COL_NAME INT64_C(0)
#define ZPF_SCRATCH_COL_MODIFIED INT64_C(1)
#define ZPF_SCRATCH_COL_SIZE INT64_C(2)
#define ZPF_SCRATCH_COL_FILES INT64_C(3)
#define ZPF_SCRATCH_COL_FOLDERS INT64_C(4)
#define ZPF_SCRATCH_COL_NAME2 INT64_C(5)
#define ZPF_SCRATCH_COL_STATE INT64_C(6)
#define ZPF_SCRATCH_COLUMNS INT64_C(7)
/* Lists the folder relative in the store, sorted by column (descending when
   nonzero), as upstream's: ".." first (with ZPF_SCRATCH_LIST_DOTS in flags,
   below the store's own level), folders before files, ties in the order
   read; times in UTC with ZPF_SCRATCH_LIST_UTC (the Time menu's UTC). Each folder row
   is counted as upstream's (its files, folders and their sizes, without
   following links or leaving the device, stopping at 2000 files or 200
   folders, "+" then). A relative path with an empty, "." or ".." component,
   or one that leads through a link or something that cannot be opened, is
   a failure with its message ("<reason> : <folder>"). */
#define ZPF_SCRATCH_LIST_DOTS INT64_C(1)
#define ZPF_SCRATCH_LIST_UTC INT64_C(2)
int64_t zpf_scratch_list_open(const char *base, const char *leaf, const char *relative, int64_t column,
                              int64_t descending, int64_t flags, ZpfScratchList **list, ZpfTextLookup lookup,
                              void *user, char *message, int64_t mcap);
void zpf_scratch_list_close(ZpfScratchList *list);
/* The rows, ".." included. */
int64_t zpf_scratch_list_count(const ZpfScratchList *list);
/* What a row is: these flags, or ZPFM_ERR_INVALID_ARG past the rows. */
#define ZPF_SCRATCH_ROW_FOLDER INT64_C(1)    /* a folder: Enter goes into it */
#define ZPF_SCRATCH_ROW_LINK INT64_C(2)      /* a link: opening it is refused */
#define ZPF_SCRATCH_ROW_PARENT INT64_C(4)    /* "..": Enter goes up; never deleted */
#define ZPF_SCRATCH_ROW_PROTECTED INT64_C(8) /* Delete refuses it (zpf_scratch_list_check) */
#define ZPF_SCRATCH_ROW_KEPT INT64_C(16)     /* mail attachments or recovery copies: asked twice */
int64_t zpf_scratch_list_row(const ZpfScratchList *list, int64_t row);
/* A row's state (ZPF_SCRATCH_STATE_*). */
int64_t zpf_scratch_list_state(const ZpfScratchList *list, int64_t row);
/* A row's cell as upstream's list shows it: the name; Modified to the
   minute (local, or UTC with 'Z' as the list was opened); Size
   in bytes, then KB, MB and GB each from 10000 of the smaller unit; Files
   ("Link" for a link) and Folders, empty for none; Name-2, the one entry of
   a folder holding exactly one; the state's words. Buffer convention of
   zpfm_text.h. */
int64_t zpf_scratch_list_cell(const ZpfScratchList *list, int64_t row, int64_t column, ZpfTextLookup lookup,
                              void *user, char *text, int64_t cap);
/* A column's header. Buffer convention of zpfm_text.h. */
int64_t zpf_scratch_list_header(int64_t column, ZpfTextLookup lookup, void *user, char *text, int64_t cap);
/* The sort a click on column's header (or Ctrl+F3, F5, F6: Name, Modified,
   Size) gives, as upstream's: the same column turns the order round;
   another sorts ascending by name or Name-2, descending otherwise. Gives the
   new descending; column becomes clicked. */
int64_t zpf_scratch_list_sort_next(int64_t column, int64_t descending, int64_t clicked);
/* The rows a listing shows selected and focused, as upstream's Reload: the
   rows named in select (count names) selected and the one named focus (NULL
   or "" for none) focused; when no row has that name, the first row is
   focused, and selected too when no name was given to select. Names are
   Name cells ("..", the parent row's). A frontend passes the names of the
   rows selected and focused when it reads the folder again (Refresh, a
   sort, after Delete), the folder it left going up (".." or Parent), and
   none entering a folder. Writes the selected rows, in the list's order, to
   rows (room for zpf_scratch_list_count's) and the focused row to *focused
   (-1 for an empty list); gives how many are selected. */
int64_t zpf_scratch_list_focus(const ZpfScratchList *list, const char *const *select, int64_t count,
                               const char *focus, int64_t *rows, int64_t *focused);
/* The list's words. Buffer convention of zpfm_text.h. */
#define ZPF_SCRATCH_TEXT_TITLE INT64_C(1)    /* "Delete Temporary Files" */
#define ZPF_SCRATCH_TEXT_FOLDER INT64_C(2)   /* the folder listed, its path with a trailing "/" */
#define ZPF_SCRATCH_TEXT_RELATIVE INT64_C(3) /* the folder listed, relative to the store */
#define ZPF_SCRATCH_TEXT_PARENT INT64_C(4)   /* the folder above it, relative ("" at the store's level) */
#define ZPF_SCRATCH_TEXT_LEFT INT64_C(5)     /* the name of the listed folder in the one above */
#define ZPF_SCRATCH_TEXT_FILTER INT64_C(6)   /* the filter's words: what is listed */
#define ZPF_SCRATCH_TEXT_LINK INT64_C(7)     /* opening a link is refused: upstream's words */
#define ZPF_SCRATCH_TEXT_FAILURE INT64_C(8)  /* the last failure, "<reason> : <path>" (NO_MEM: none) */
#define ZPF_SCRATCH_TEXT_DELETE INT64_C(9)   /* the button: "Delete" */
int64_t zpf_scratch_list_text(const ZpfScratchList *list, int64_t what, ZpfTextLookup lookup, void *user,
                              char *text, int64_t cap);
/* A row's path: relative to the store (to list it), or with full nonzero its
   whole path (to open it outside). Buffer convention of zpfm_text.h. */
int64_t zpf_scratch_list_path(const ZpfScratchList *list, int64_t row, int64_t full, char *text, int64_t cap);
/* A row's Properties, as upstream's box shows them, read again from disk:
   its name, attributes, folders, files, size and time, and for a folder
   holding one entry that entry's. An item that has gone is a failure
   (ZPF_SCRATCH_TEXT_FAILURE says it). Buffer convention of zpfm_text.h. */
int64_t zpf_scratch_list_properties(ZpfScratchList *list, int64_t row, ZpfTextLookup lookup, void *user,
                                    char *text, int64_t cap);
/* What Delete does with rows (count of them, in the list's order; ".."
   left out): 0 nothing to delete; ZPF_SCRATCH_ASK upstream's question;
   ZPF_SCRATCH_ASK_KEPT that question, then the second confirmation (mail
   attachments or recovery copies among them). A protected row refuses the
   whole Delete: ZPFM_ERR_ACCESS, ZPF_SCRATCH_TEXT_FAILURE naming the first
   with its reason. */
#define ZPF_SCRATCH_ASK INT64_C(1)
#define ZPF_SCRATCH_ASK_KEPT INT64_C(2)
int64_t zpf_scratch_list_check(ZpfScratchList *list, const int64_t *rows, int64_t count);
/* The questions' words for rows: part 0 the title, 1 upstream's question
   (one row: its Properties after it, read again; several: up to 10 names,
   then "..."), 2 the second confirmation (the recovery sentence when
   recovery copies are among them). A row that has gone is a failure
   (ZPF_SCRATCH_TEXT_FAILURE). Buffer convention of zpfm_text.h. */
int64_t zpf_scratch_list_question(ZpfScratchList *list, const int64_t *rows, int64_t count, int64_t part,
                                  ZpfTextLookup lookup, void *user, char *text, int64_t cap);
/* Deletes rows permanently, in order, each only while it is what was
   listed and its session has ended (held for the removal, and refused when
   it now holds data 7zpfm did not make), as upstream's: a folder with
   everything in it, never following a link or leaving the device. Stops at
   the first failure: its result, ZPF_SCRATCH_TEXT_FAILURE naming it; the
   rows before it are gone. A protected row is refused
   (zpf_scratch_list_check). */
int64_t zpf_scratch_list_delete(ZpfScratchList *list, const int64_t *rows, int64_t count,
                                ZpfTextLookup lookup, void *user);
#ifdef __cplusplus
}
#endif
#endif
