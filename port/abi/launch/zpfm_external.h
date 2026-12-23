#ifndef ZPFM_EXTERNAL_H
#define ZPFM_EXTERNAL_H
#include "../zpfm.h"
#include "../archive/zpfm_operation_identity.h"
#include "../text/zpfm_text.h"
#include "zpfm_open_safety.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Another program's use of a file: Open Outside, View, Edit and Diff, in one
   policy for both frontends.

   An archive member is handed over as upstream's OpenItemInArchive hands it:
   extracted on its own, without its path, into an empty private folder (a
   recovery item of the scratch store, scratch/zpfm_scratch.h). When the
   program has finished with it (the user says so, or its end is trusted:
   zpf_external_notice), the copy is read back; an edited copy is written into
   the archive after upstream's question, and then the copy goes. A file on
   disk is handed over as it is.

   Stage, check and write-back are synchronous and take an operation's
   callbacks (progress, cancel, the password): run them on its worker. The
   frontend asks its questions between steps. A file handle is used from one
   thread at a time and touches nothing on disk when freed.

   Failures return an engine result. With message (when non-NULL) a failure of
   the copy itself is worded, in the lookup's words, "<reason> : <path>", empty
   when it does not fit mcap; a failure of the archive (its events said what failed,
   or the result's own words say it), out of memory and an invalid argument
   give an empty message. */
#define ZPF_EXTERNAL_ABI_VERSION INT64_C(1)
int64_t zpf_external_abi_version(void);

typedef struct ZpfExternalFile ZpfExternalFile;

/* Extracts member name of the view into folder, an empty folder the caller
   made 0700 (a recovery item): one regular file, named after the member's last
   component. With ZPF_OPEN_PURPOSE_TEXT (View, Edit, Diff) the copy loses its
   execute bits, being a document; ZPF_OPEN_PURPOSE_DESKTOP keeps them, so the
   open-safety check sees an executable. Either way its owner can read it. A
   member that is a folder, a link or a special file is refused, a folder
   before anything is extracted (a frontend refuses one before staging,
   ZPF_EXTERNAL_TEXT_NOT_FILE, as a folder gives all its files). After a
   failure folder
   holds what was extracted: the caller discards it, as a copy that never
   reached a program is not a recovery copy. */
int64_t zpf_external_stage(const ZpfOperationIdentity *identity, const char *name, const char *folder,
                           int64_t purpose, const ZpfmUpdateCallbacks *callbacks, ZpfExternalFile **file,
                           ZpfTextLookup lookup, void *user, char *message, int64_t mcap);
/* The copy's path, and its folder. Buffer convention of zpfm_text.h. */
int64_t zpf_external_path(const ZpfExternalFile *file, char *path, int64_t cap);
int64_t zpf_external_folder(const ZpfExternalFile *file, char *path, int64_t cap);
void zpf_external_free(ZpfExternalFile *file);

/* Reads the copy back (callbacks: progress and cancel) and tells whether the
   program changed it since it was staged, or removed it. A copy that is no
   longer a regular file, cannot be read, or changed while it was read is a
   failure, worded; the copy is kept. */
#define ZPF_EXTERNAL_UNCHANGED INT64_C(0)
#define ZPF_EXTERNAL_CHANGED INT64_C(1)
#define ZPF_EXTERNAL_GONE INT64_C(2)
int64_t zpf_external_check(ZpfExternalFile *file, const ZpfmReadCallbacks *callbacks, int64_t *state,
                           ZpfTextLookup lookup, void *user, char *message, int64_t mcap);
/* Whether the view can take an edited copy back, said before upstream's
   question as upstream says "Read-only" (IsThereReadOnlyFolder): 1, or 0 with
   *reason (ZPF_OPERATION_MUTATION_*). The answer is the view's when identity
   was captured from it (zpf_archive_write_state then), as upstream keeps its
   answer from the open: nothing is opened or asked, so it may be asked on
   the frontend's own thread. A view that could not tell, or has changed
   since, is 1: the write-back, which probes the archive, says. Out of
   memory examining the view is ZPFM_ERR_NO_MEM. */
int64_t zpf_external_writable(const ZpfOperationIdentity *identity, int64_t *reason);
/* Why a view cannot take a copy back: zpf_operation_mutation_reason_text
   (text/zpfm_text.h) words the reason. */
/* Writes the copy into the view as member name, after the user's Yes. As
   upstream, the copy as it is now is written, also a save made after the
   question, with its time and mode, less the mode bits staging changed (a
   document's execute bits come back). The write-back's own private copy
   (zpf_operation_mutation_writeback) is the only one; a copy that changes
   while it is copied is refused, worded (a save in progress is not taken
   torn). The view is probed first (callbacks->read): one that cannot be
   written gives ZPFM_ERR_NOT_SUPPORTED and *reason. Success invalidates
   identity. The copy is kept either way. */
int64_t zpf_external_writeback(ZpfExternalFile *file, const ZpfOperationIdentity *identity, const char *name,
                               const ZpfmUpdateCallbacks *callbacks, int64_t *reason, ZpfTextLookup lookup,
                               void *user, char *message, int64_t mcap);
/* Removes the copy, as upstream's DeleteDirAndFile: only the copy, and only
   while it is as last read (by a check or a write-back; a copy changed since
   is kept, ZPFM_ERR_CHANGED); then its folder, when nothing else is in it.
   Other files there (the program's own) are kept and the folder named
   (ZPFM_ERR_EXISTS). A copy the program removed: its folder only. */
int64_t zpf_external_remove(ZpfExternalFile *file, ZpfTextLookup lookup, void *user, char *message,
                            int64_t mcap);

/* The external-file notice, the deliberate difference from upstream, which
   takes the program's end for the end of its use (DIVERGENCES.md, "You say
   when you have finished with the file"). elapsed_ms is how long the program
   ran, -1 when its end is not known (an application bundle handed the file).
   Shown, with "Show this next time", unless FM/ShowExternalFileNotice reads
   false. Hidden, the copy is checked at once as upstream checks it, unless
   the program ended within ZPF_EXTERNAL_LAUNCHER_MS: a launcher that handed
   the file on, whose end tells nothing, so the notice is shown without the
   check box. */
#define ZPF_EXTERNAL_NOTICE_NONE INT64_C(0)
#define ZPF_EXTERNAL_NOTICE_SHOW INT64_C(1)
#define ZPF_EXTERNAL_NOTICE_LAUNCHER INT64_C(2)
#define ZPF_EXTERNAL_LAUNCHER_MS INT64_C(2000)
int64_t zpf_external_notice(int64_t elapsed_ms);
/* Hides the notice from now on: ZPFM_OK, or why it could not be saved (it is
   then shown next time: ZPF_EXTERNAL_TEXT_SAVE_FAILED). */
int64_t zpf_external_notice_hide(void);

/* Texts, in the lookup's words; argument fills %1, or upstream's {0} (a
   name, a path, or paths one per line). Buffer convention of zpfm_text.h.
   The update texts are also those of leaving a changed archive inside an
   archive (zpfm_navigation.h). */
#define ZPF_EXTERNAL_TEXT_TITLE INT64_C(1)          /* "External file" */
#define ZPF_EXTERNAL_TEXT_NOTICE INT64_C(2)         /* close it, then Finished; argument: the copy */
#define ZPF_EXTERNAL_TEXT_LAUNCHER INT64_C(3)       /* the sentence before it, shown although hidden */
#define ZPF_EXTERNAL_TEXT_EXPLAIN INT64_C(4)        /* what hiding the notice does */
#define ZPF_EXTERNAL_TEXT_SHOW_AGAIN INT64_C(5)     /* "Show this next time" */
#define ZPF_EXTERNAL_TEXT_FINISHED INT64_C(6)       /* "Finished Using File" */
#define ZPF_EXTERNAL_TEXT_KEEP INT64_C(7)           /* "Keep Recovery", the default */
#define ZPF_EXTERNAL_TEXT_DIFF_TITLE INT64_C(8)     /* "External Diff files" */
#define ZPF_EXTERNAL_TEXT_DIFF_NOTICE INT64_C(9)    /* argument: the copies */
#define ZPF_EXTERNAL_TEXT_DIFF_FINISHED INT64_C(10) /* "Finished Using Files" */
#define ZPF_EXTERNAL_TEXT_MODIFIED_TITLE INT64_C(11) /* "Modified Diff files" */
#define ZPF_EXTERNAL_TEXT_MODIFIED INT64_C(12)      /* argument: the copies */
#define ZPF_EXTERNAL_TEXT_DISCARD INT64_C(13)       /* "Discard Changes" */
#define ZPF_EXTERNAL_TEXT_KEPT INT64_C(14)          /* "The copy was kept: %1" */
#define ZPF_EXTERNAL_TEXT_SAVE_FAILED INT64_C(15)   /* the preference could not be saved */
#define ZPF_EXTERNAL_TEXT_CANNOT_START INT64_C(16)  /* upstream's "Cannot start editor." */
#define ZPF_EXTERNAL_TEXT_NO_PROGRAM INT64_C(17)    /* none configured or found: where to choose one */
#define ZPF_EXTERNAL_TEXT_NO_PAIR INT64_C(18)       /* Diff without two inputs */
#define ZPF_EXTERNAL_TEXT_NOT_FILE INT64_C(19)      /* only a file is handed over: a folder is not */
#define ZPF_EXTERNAL_TEXT_UPDATE_TITLE INT64_C(20)  /* "Update archive" */
#define ZPF_EXTERNAL_TEXT_UPDATE_QUESTION INT64_C(21) /* upstream's question; argument: the item's name */
#define ZPF_EXTERNAL_TEXT_CANNOT_UPDATE INT64_C(22) /* "Cannot update file", then the copy; argument: its path */
/* upstream's "Too many items": more to open than zpf_open_selection_allowed
   allows, or a folder over a frontend's own limit of rows */
#define ZPF_EXTERNAL_TEXT_TOO_MANY INT64_C(23)
int64_t zpf_external_text(int64_t what, const char *argument, ZpfTextLookup lookup, void *user, char *text,
                          int64_t cap);
/* What a desktop opener that failed says: the item's name, then what the
   opener wrote to its error output (output, may be NULL; at most its first 4
   KiB are kept), or else its exit status. */
int64_t zpf_external_opener_text(const char *name, int64_t status, const char *output, ZpfTextLookup lookup,
                                 void *user, char *text, int64_t cap);

/* Configured commands (FM/Viewer, FM/Editor, FM/Diff) run without a shell,
   their program as upstream's SplitCmdLineSmart reads it: the text trimmed of
   spaces, tabs and line feeds; a leading double-quoted string, closed by a
   quote that ends the text or is followed by a space, is the program, and the
   rest are its arguments; otherwise the whole text is the program, spaces and
   quotes included, with none (Browse writes a chosen program's path as it
   is). The arguments are separated by spaces and tabs only (a line feed or
   carriage return inside the text is part of its word); double quotes group,
   and \" and \\ stand for " and \ inside or outside them (any other
   backslash is itself); an unmatched quote runs to the end. An empty text is
   no words. Words go to out one after another, each ending in NUL; *count is
   their number. Returns the bytes they need, or an engine result; out is
   written only when cap holds them all. */
int64_t zpf_command_split(const char *command, char *out, int64_t cap, int64_t *count);
/* The program a command's first word names: an absolute path as it is; a name
   without '/' in the first folder of search (a PATH value) that holds a
   regular executable file of that name; a relative path with '/' is not
   looked up, as it would depend on the working folder. ZPFM_ERR_NOT_FOUND
   when there is none, or when the program named is not an executable regular
   file, through links (any failure to tell): it cannot start, and View, Edit
   and Diff say it as one not found. Buffer convention of zpfm_text.h. */
int64_t zpf_command_program(const char *word, const char *search, char *out, int64_t cap);
/* The Editor page's "...", as upstream's Edit_BrowseForFile: where the
   chooser starts, the program command names (its first word,
   zpf_command_split) as zpf_command_program finds it in search, shown in
   its folder; the word as it is when none is found (a chooser that takes a
   name shows it, as upstream's); "" for no command. Buffer convention of
   zpfm_text.h. */
int64_t zpf_command_browse_start(const char *command, const char *search, char *out, int64_t cap);
/* The command a path chosen there makes: the path as it is, replacing the
   whole command, trimmed of spaces, tabs and line feeds as upstream's Trim;
   "" when nothing is left, which keeps the field. Buffer convention. */
int64_t zpf_command_browse_chosen(const char *path, char *out, int64_t cap);
/* A configured command, split: which is 0 View, 1 Editor, 2 Diff. An empty
   or absent View or Editor command is the platform's default: on macOS
   /usr/bin/open -a TextEdit; on Linux the desktop's own text editor
   (desktop: XDG_CURRENT_DESKTOP, may be NULL), or the first of the others,
   found in search; none found is ZPFM_ERR_NOT_FOUND. An empty Diff command is
   no words (count 0): Diff is not configured. A settings store that cannot be
   read gives the default, as upstream's registry reads do. Output as for
   zpf_command_split. */
int64_t zpf_command_read(int64_t which, const char *desktop, const char *search, char *out, int64_t cap,
                         int64_t *count);

/* Diff's two inputs, as upstream's CApp::DiffFiles pairs them. The focused
   panel's selection: its two items; or its one item and, with a second panel,
   that panel's one selected item, or else the same relative name in that
   panel's folder (its last component when only the focused panel is in Flat
   View). Without a pair, ZPFM_ERR_NOT_FOUND: "Diff requires two selected
   items, or one item and a second panel." (ZPF_EXTERNAL_TEXT_NO_PAIR), where
   upstream says nothing. names are the panels' selected names, in selection
   order; other_count is -1 without a second panel. *second_panel is 0 when
   the second input is the focused panel's second item, 1 when it is in the
   other panel; second gets its name (buffer convention of zpfm_text.h). */
int64_t zpf_diff_pair(int64_t count, const char *const *names, int64_t flat, int64_t other_count,
                      const char *const *other_names, int64_t other_flat, int64_t *second_panel, char *second,
                      int64_t cap);
/* macOS download quarantine for a new mail attachment of the items (names in
   directory), the rule the core applies to extracted and copied output: the
   first quarantined input's value, a folder's items included, links taken as
   themselves (never their targets), at any path length, without the
   Gatekeeper approval bits recorded for that input (0x0020 assessed, 0x0040
   user approved). Read it while the items are there: Delete files after
   compression removes them. Returns the value's size with its NUL (buffer
   convention; at most 4,096 bytes and its NUL; 1, an empty value, for none and
   always off macOS). An item, value or folder that cannot be read gives a
   negative result, rather than an attachment without its quarantine, failed
   the item's path (buffer convention) and *error the system's reason (errno).
   cancel (may be NULL) is asked before each item and folder entry the walk
   reads: nonzero ends it with ZPFM_ERR_ABORTED, failed empty and *error 0. */
int64_t zpf_attachment_quarantine(const char *directory, const char *const *names, int64_t count, char *value,
                                  int64_t capacity, char *failed, int64_t failed_capacity, int64_t *error,
                                  int64_t (*cancel)(void *), void *cancel_data);
/* Gives the attachment at path that value: nothing for an empty one, nor on a
   volume without extended attributes. 0, or a negative result with *error the
   system's reason (errno). */
int64_t zpf_attachment_quarantine_mark(const char *path, const char *value, int64_t *error);
#ifdef __cplusplus
}
#endif
#endif
