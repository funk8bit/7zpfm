#ifndef ZPFM_OPEN_SAFETY_H
#define ZPFM_OPEN_SAFETY_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* One "safe to open" policy for both frontends, applied before a filesystem
   item or archive member is handed to another program (desktop open,
   View/Edit, Diff). Names are untrusted UTF-8.

   Disguised names are refused for every purpose. This ports upstream
   CPanel::IsVirus_Message: five or more consecutive space characters (ASCII
   space, tab, NBSP, Unicode space separators, zero-width space) and U+202E.
   It also refuses every bidirectional embedding, override and isolate control
   (U+202A-U+202E, U+2066-U+2069), control characters (C0, DEL, C1, line and
   paragraph separators) and invalid UTF-8, which includes a name that was
   not UTF-8 on the system: its text holds escape characters (U+EF80-U+EFFF,
   zpfm_text.h).

   A desktop open needs confirmation for executables and scripts: names with a
   known executable or script extension, items with any execute permission bit,
   or items that the frontend's native type system classifies as executable,
   script or launcher types. View/Edit/Diff pass the item to a viewer as a
   document, so only the name check applies there. */
#define ZPF_OPEN_SAFETY_ABI_VERSION INT64_C(3)

/* Purposes. */
#define ZPF_OPEN_PURPOSE_DESKTOP INT64_C(0) /* the system's default handler */
#define ZPF_OPEN_PURPOSE_TEXT INT64_C(1)    /* a configured viewer, editor or Diff */

/* Decisions. */
#define ZPF_OPEN_ALLOW INT64_C(0)
#define ZPF_OPEN_CONFIRM INT64_C(1)
#define ZPF_OPEN_REFUSE INT64_C(2)

/* Reason bits. */
#define ZPF_OPEN_REASON_SPACES INT64_C(1)      /* a long run of spaces hides the type */
#define ZPF_OPEN_REASON_BIDI INT64_C(2)        /* bidirectional control character */
#define ZPF_OPEN_REASON_CONTROL INT64_C(4)     /* control character */
#define ZPF_OPEN_REASON_INVALID INT64_C(8)     /* not valid UTF-8 (a byte's escape too) */
#define ZPF_OPEN_REASON_EXTENSION INT64_C(16)  /* executable or script extension */
#define ZPF_OPEN_REASON_EXECUTE INT64_C(32)    /* an execute permission bit */
#define ZPF_OPEN_REASON_NATIVE INT64_C(64)     /* native executable/script type */

int64_t zpf_open_safety_abi_version(void);

/* mode is the item's POSIX st_mode, or -1 when unknown. native_executable is 1
   when the frontend's type system classifies the item as executable, script
   or launcher, otherwise 0. Returns a decision, or ZPFM_ERR_INVALID_ARG.
   *reasons receives every reason bit that applies. */
int64_t zpf_open_safety(const char *name, int64_t purpose, int64_t mode,
                        int64_t native_executable, int64_t *reasons);
/* The same for the item at path (may be NULL: the name only), with the mode
   of what the system opens: a link's target's, unknown (-1) for a link whose
   target has gone. A link to a document is a document. A path that cannot
   be examined (no permission, an I/O error, out of memory) gives its reason
   as a negative result, never a decision made without its mode. */
int64_t zpf_open_safety_path(const char *name, int64_t purpose, const char *path,
                             int64_t native_executable, int64_t *reasons);
/* What the frontend shows for a decision, in the lookup's words: for
   ZPF_OPEN_REFUSE, upstream's IDS_VIRUS (for a long run of spaces) or the
   same for hidden direction or control characters, then the name escaped;
   for ZPF_OPEN_CONFIRM the question, naming it, asked with Open and Cancel,
   Cancel the default. Empty (1 byte) for ZPF_OPEN_ALLOW. Buffer convention of
   text/zpfm_text.h. */
int64_t zpf_open_safety_text(const char *name, int64_t decision, int64_t reasons,
                             ZpfTextLookup lookup, void *user, char *text, int64_t cap);

/* One-line display form of an untrusted name for prompts. Backslash becomes
   "\\". Control, bidirectional, format and non-ASCII space characters become
   \u{XXXX}. A run of one space character is shown once, followed by a
   multiplication sign (U+00D7) and its length, e.g. 40 spaces become
   "\u{0020}" "\xC3\x97" "40". A single ASCII space stays literal. Invalid bytes
   become \x{XX}. Returns the length of the result without its NUL, and writes
   it when capacity exceeds that length. */
int64_t zpf_open_safety_escape(const char *name, char *out, int64_t capacity);

/* Whether a selection of count items may be opened at once: 1, or 0 for more
   than upstream's limit of 20, when nothing is opened and "Too many items" is
   said (CPanel::OpenSelectedItems). Each item of an allowed selection is
   opened, and one that fails is reported and the rest are still opened. */
#define ZPF_OPEN_SELECTION_LIMIT INT64_C(20)
int64_t zpf_open_selection_allowed(int64_t count);

/* What Open does with one item of a selection of count, as upstream's
   OpenSelectedItems, OpenFocusedItemAsInternal and OpenItem, and View and
   Edit with the focused item (name "" for none), as its EditItem. mode is
   ZPFM_OPEN_DEFAULT (Open), ZPFM_OPEN_INSIDE (Open Inside, *, #),
   ZPFM_OPEN_OUTSIDE, ZPFM_OPEN_VIEW or ZPFM_OPEN_EDIT; folder is 1 for a
   folder, ZPF_OPEN_PARENT for the focused parent row "..",
   ZPF_OPEN_PARENT_SELECTED for it focused and selected. Returns steps, in
   order, 0 when the item is not opened (the parent row where it does not go
   up; a folder or the parent row for Edit), or ZPFM_ERR_INVALID_ARG:
   - ZPF_OPEN_STEP_TOTALS: View counts first the totals of the folders among
     the operated items (zpf_metadata_scan_operated: none off disk), whatever
     is focused; once it has counted any, or the count did not end ZPFM_OK,
     nothing is opened: the panel shows the totals, and a failure but a
     cancel is said. Then View, as Edit, hands only a file over (CHECK and
     EXTERNAL);
   - ZPF_OPEN_STEP_UP: the parent row goes up, alone: Open while it is
     selected, whatever else is (OpenSelectedItems), Open Inside while it is
     focused (OpenFocusedItemAsInternal);
   - ZPF_OPEN_STEP_PARENT: Open Outside on the parent row, selected with
     nothing else (OpenSelectedItems): zpf_open_parent_folder's folder goes to
     the system, its name checked first (zpf_open_safety_path), alone;
   - ZPF_OPEN_STEP_CHECK: the name is checked first (zpf_open_safety,
     ZPF_OPEN_PURPOSE_TEXT) and a disguised one refused: whenever the item may
     go to another program. Open Inside never checks, as upstream's does not;
   - ZPF_OPEN_STEP_NAVIGATE: it is opened in the panel (a folder entered, a
     file opened as an archive). With several items Open enters only a
     folder, and only the first: ZPF_OPEN_STEP_LAST says the selection's other
     items are not opened, as upstream's loop stops there;
   - ZPF_OPEN_STEP_EXTERNAL: it goes to another program: at once, or after
     NAVIGATE only when zpf_open_next says so.
   A selection over ZPF_OPEN_SELECTION_LIMIT opens nothing (zpf_open_selection_allowed). */
#define ZPF_OPEN_STEP_CHECK INT64_C(1)
#define ZPF_OPEN_STEP_NAVIGATE INT64_C(2)
#define ZPF_OPEN_STEP_EXTERNAL INT64_C(4)
#define ZPF_OPEN_STEP_LAST INT64_C(8)
#define ZPF_OPEN_STEP_UP INT64_C(16)
#define ZPF_OPEN_STEP_TOTALS INT64_C(32)
#define ZPF_OPEN_STEP_PARENT INT64_C(64)
#define ZPF_OPEN_PARENT INT64_C(2)
#define ZPF_OPEN_PARENT_SELECTED INT64_C(3)
int64_t zpf_open_plan(const char *name, int64_t mode, int64_t folder, int64_t count);
/* The folder on disk that holds path, a folder or an archive as the panel shows
   it, as upstream's OpenFolderExternal takes it for ".."; "" when there is
   none (the root folder, an archive inside another). ZPFM_TEXT_RESULT. */
int64_t zpf_open_parent_folder(const char *path, char *out, int64_t capacity);
/* After NAVIGATE failed with result: say nothing (a cancel, and Open Inside on
   a file that is not an archive: zpf_open_failure_silent), say the failure,
   say upstream's "Cannot open encrypted archive '{0}'. Wrong password?" (a
   password declined after one failed: nothing goes to another program), or
   hand it to another program (Open on a file that is not an archive). */
#define ZPF_OPEN_NEXT_SILENT INT64_C(0)
#define ZPF_OPEN_NEXT_REPORT INT64_C(1)
#define ZPF_OPEN_NEXT_WRONG_PASSWORD INT64_C(2)
#define ZPF_OPEN_NEXT_EXTERNAL INT64_C(3)
int64_t zpf_open_next(int64_t steps, int64_t mode, int64_t result);

/* What an Open, Open Inside, Open Inside * or # whose NAVIGATE step failed
   with result says about path, in the lookup's words, as zpf_open_next
   decides: nothing for SILENT and EXTERNAL; upstream's "Cannot open encrypted
   archive '{0}'. Wrong password?" for WRONG_PASSWORD; otherwise "Cannot open
   %1: %2", the result's reason followed by ": " and detail, the engine's
   detail (zpfm_last_message), when there is one, as a folder that does not
   open is said (DIVERGENCES.md, more detail). Said once: 7zFM says such a
   failure on disk twice (docs/upstream-fixes.md). Text-result convention
   (zpfm_text.h). */
int64_t zpf_open_failure_text(int64_t steps, int64_t mode, int64_t result, const char *path, const char *detail,
    ZpfTextLookup lookup, void *user, char *out, int64_t capacity);

/* Whether a desktop action (the file manager's context menu) works on path,
   as upstream's shell extension hands a selection to 7zG: Extract and Test
   ("extract", "here", "extract_to", "test") leave out an absolute path that
   no longer exists (EnumDirItems), and with none left upstream's "Cannot
   find archive" is said; the other actions keep every path, and every action
   keeps a path that is not absolute (zpf_cli_desktop_selection refuses it as
   not local). Returns 1 to keep it, 0 to leave it out, ZPFM_ERR_INVALID_ARG
   for a NULL action or path. */
int64_t zpf_desktop_selection_keeps(const char *action, const char *path);

/* Whether an archive that did not open says nothing, as upstream's panel says
   nothing (PanelItemOpen.cpp): a cancelled open (ZPFM_ERR_ABORTED), and with
   Open Inside (inside nonzero) a file that is not an archive
   (ZPFM_ERR_NO_FORMAT; a declined password is ZPFM_ERR_WRONG_PASSWORD and is
   said). Returns 1 or 0. */
int64_t zpf_open_failure_silent(int64_t result, int64_t inside);

#ifdef __cplusplus
}
#endif
#endif
