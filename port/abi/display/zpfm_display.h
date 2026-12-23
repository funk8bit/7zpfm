#ifndef ZPFM_DISPLAY_H
#define ZPFM_DISPLAY_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_DISPLAY_ABI_VERSION INT64_C(1)
int64_t zpf_display_abi_version(void);
/* Internal static seam; frozen dynamic ABI version 2 is unchanged.
   Preserve marked items; OS selection becomes {item}; focus=anchor=item.
   Item must be in the current snapshot. Invalid input leaves state unchanged. */
int64_t zpf_display_focus(ZpfmFolder *, int64_t item);
/* The Edit menu's Select All, Deselect All and Invert Selection, as
   upstream's SelectAll and InvertSelection (PanelSelect.cpp): op is
   ZPFM_SEL_OP_SELECT_ALL (arg 1 to select, 0 to deselect) or
   ZPFM_SEL_OP_INVERT. Outside alternative selection mode (alternative 0) as
   zpfm_folder_sel_apply: the OS selection follows the marks. In it
   (alternative 1) the marks change alone, as upstream's UpdateSelection
   leaves the list's own selection: the focused row stays selected, so with
   every mark gone it is still what a command acts on. Another op, or
   alternative neither 0 nor 1, is ZPFM_ERR_INVALID_ARG. */
int64_t zpf_display_marks(ZpfmFolder *, int64_t op, int64_t arg, int64_t alternative);
/* Copy a whole selection at once, in item order: what is ZPFM_SEL_OS,
   ZPFM_SEL_MARKED or ZPFM_SEL_OPERATED, or ZPF_SEL_OPERATED_SHOWN: in Tree
   view the operated items less the hidden ones (zpfm_tree.h), elsewhere
   ZPFM_SEL_OPERATED. *count receives the selection size; min(size,
   capacity) items are written. Statically linked; no capability bit. */
#define ZPF_SEL_OPERATED_SHOWN INT64_C(16)
int64_t zpf_display_selection(ZpfmFolder *, int64_t what, int64_t *items, int64_t capacity,
                              int64_t *count);
/* Every mark cleared, as a command clears the selection it acted on
   (upstream's KillSelection after a copy, a move or a drag): in Tree view
   the hidden items' too, where Deselect All clears the shown rows'
   (zpfm_tree.h). The focus stays. Outside alternative selection mode
   (alternative 0) the OS selection follows the marks; in it (alternative 1)
   it stays, as upstream's UpdateSelection leaves the list's own selection,
   so the focused row stays selected and is what a command acts on.
   alternative neither 0 nor 1 is ZPFM_ERR_INVALID_ARG. */
int64_t zpf_display_clear(ZpfmFolder *, int64_t alternative);
/* Select... and Deselect... by mask, as upstream's SelectSpec: the items
   whose names the mask matches are marked (select 1) or unmarked (select 0),
   in Tree view the shown rows only. Outside alternative selection mode
   (alternative 0) as zpfm_folder_sel_mask: the OS selection follows the
   marks. In it (alternative 1) the marks change alone, as upstream's
   UpdateSelection leaves the list's own selection. A NULL mask, or select
   or alternative neither 0 nor 1, is ZPFM_ERR_INVALID_ARG. */
int64_t zpf_display_mask(ZpfmFolder *, const char *mask, int64_t select, int64_t alternative);
/* The rows the list shows, ".." aside: in Tree view the shown items
   (zpfm_tree.h), else every item. zpfm_folder_get_order gives the item of
   each. */
int64_t zpf_display_rows(ZpfmFolder *, int64_t *rows);
/* What a panel keeps when it lists a folder again, as upstream's
   SaveSelectedState and RefreshListCtrl (PanelItems.cpp): the marked items'
   names, the focused item's name, whether it was selected, and its display
   position. zpf_display_restore applies a state to a new listing, after its
   sort: items with a kept name are marked, the item with the focused name is
   focused (and selected when it was); when no item has that name, the item
   at the kept position (the last one when fewer are listed; the first when
   nothing was focused) is focused, not selected. Outside alternative
   selection mode (alternative 0) the marked items are selected too; in it
   (alternative 1) only that focused row is, as upstream lists the items of
   its single-selection list unselected (RefreshListCtrl). Either way the
   start of an alternative Shift-click is the first row again
   (_startGroupSelect); alternative neither 0 nor 1 is ZPFM_ERR_INVALID_ARG.
   Names are NAME values (item paths in Flat View). zpf_display_named makes the state Up leaves behind,
   as upstream's OpenParentFolder: the item named focus focused and selected
   (marked too, except in alternative selection mode), nothing else marked. */
typedef struct ZpfDisplayState ZpfDisplayState;
int64_t zpf_display_save(ZpfmFolder *, ZpfDisplayState **out);
int64_t zpf_display_named(const char *focus, int64_t alternative, ZpfDisplayState **out);
/* A saved state after a change, as upstream's PanelOperations.cpp sets it
   before it lists the folder again: focus (when not NULL) becomes the
   focused name, selected (the renamed or new item, or the old name after a
   failed rename) and marked, or in upstream's alternative selection mode
   (alternative 1) selected only; clear drops the marks (Create Folder and
   Create File, outside alternative selection mode). A saved state keeps
   whether the focused item was selected, and marked. */
int64_t zpf_display_change(ZpfDisplayState *, const char *focus, int64_t clear, int64_t alternative);
/* A NULL state is upstream's empty CSelectedState (RefreshListCtrl), what a
   folder listed for the first time shows: the first row focused, not
   selected, nothing marked. */
int64_t zpf_display_restore(ZpfmFolder *, const ZpfDisplayState *, int64_t alternative);
void zpf_display_state_free(ZpfDisplayState *);

/* Upstream's ".." item (Options' Show ".." item; PanelItems.cpp): while
   shown it is display row 0, before the items, which then start at row 1
   for zpf_display_key, zpf_display_press, a saved state's position and a
   frontend's rows; its Name is "..", the other columns are empty. A frontend
   shows it with the option on in a folder that has a parent
   (zpf_display_parent; off when a folder opens, and set before
   zpf_display_restore). It takes the focus and a selection as any row, but
   is never marked, so never operated, counted or acted on: with it focused
   zpfm_folder_sel_focus gives -1. A listing that focuses it by its place
   (upstream's empty state: the first row) selects it too, as upstream's
   RefreshListCtrl. Enter or a double click on it, focused and selected, goes
   up, as upstream's OpenSelectedItems; the command gate offers Open then,
   and Open Inside with it focused, and refuses Rename and Comment on it;
   Select by Type takes it for a folder. zpf_display_parent_state says
   whether it is focused and selected. */
int64_t zpf_display_parent(ZpfmFolder *, int64_t shown);
int64_t zpf_display_parent_state(ZpfmFolder *, int64_t *focused, int64_t *selected);

/* A key on the list, as upstream's list control takes it (7zFM handles
   none of these itself; PanelKey.cpp): Up, Down, Left, Right, Home, End,
   PageUp and PageDown move the focus, selecting as a click does (with Shift
   the range from the anchor; with Ctrl and without Shift the focus moves
   alone); Space selects the focused item alone, with Ctrl (Command or
   Control on macOS) toggles it; Insert marks the focused item and moves to
   the next one in alternative selection mode only, as upstream. Ctrl or
   Shift with Insert is not a list key (Copy, Paste), nor is Alt (Option on
   macOS) with Insert, which upstream leaves to the list control:
   ZPFM_ERR_NOT_SUPPORTED, as is any other key.
   In alternative selection mode (geometry->alternative; upstream's list is
   then a single-selection one) a move key selects the row it moves to and
   changes no mark, and Space changes nothing. Shift with an arrow is
   upstream's mark or unmark run (OnArrowWithShift, OnShiftSelectMessage):
   the first one of a run takes the mark opposite to the focused row's (a
   mark from ".."), and each gives the run's mark to the rows from the
   focused one to the one it moves to, both included, ".." never; a row
   that cannot move (the last one; Left and Right in Details) takes it
   alone. Every other mark stays, and the row moved to is selected. Shift
   with Home, End, PageUp or PageDown moves as without Shift. A run lasts
   until Shift is pressed again, ZPF_KEY_SHIFT_PRESSED, which a frontend
   sends when the Shift key itself goes down on the list (upstream's
   VK_SHIFT; it changes nothing else, in either mode), or the folder is
   listed again (zpf_display_restore). Geometry is what the
   view shows: in Details and Tree view PageUp and PageDown go to the first
   or last fully visible row first, then a page less one; in the other modes
   a page, and Up and Down in the icon modes and Left and Right in List move
   by stride.
   *show_row is the display row to scroll to, -1 for none. */
#define ZPF_KEY_UP INT64_C(1)
#define ZPF_KEY_DOWN INT64_C(2)
#define ZPF_KEY_LEFT INT64_C(3)
#define ZPF_KEY_RIGHT INT64_C(4)
#define ZPF_KEY_HOME INT64_C(5)
#define ZPF_KEY_END INT64_C(6)
#define ZPF_KEY_PAGE_UP INT64_C(7)
#define ZPF_KEY_PAGE_DOWN INT64_C(8)
#define ZPF_KEY_SPACE INT64_C(9)
#define ZPF_KEY_INSERT INT64_C(10)
#define ZPF_KEY_SHIFT_PRESSED INT64_C(11)
#define ZPF_KEY_SHIFT INT64_C(1)
#define ZPF_KEY_CTRL INT64_C(2)
#define ZPF_KEY_ALT INT64_C(4)
typedef struct ZpfListGeometry {
  int64_t struct_size;
  int64_t mode;        /* ZPF_LIST_MODE_* (zpfm_view.h) */
  int64_t first;       /* Details: the first fully visible display row */
  int64_t last;        /* Details: the last fully visible display row */
  int64_t page;        /* the other modes: the rows a page moves */
  int64_t stride;      /* the icon modes: rows per line; List: rows per column */
  int64_t rtl;         /* right-to-left: Left and Right swap */
  int64_t alternative; /* upstream's alternative selection mode */
} ZpfListGeometry;
int64_t zpf_display_key(ZpfmFolder *, int64_t key, int64_t modifiers, const ZpfListGeometry *,
                        int64_t *show_row);
/* A left press on a display row, or -1 for blank space (and, with Full row
   select off, a cell outside the Name column), as upstream's list takes it:
   on a row a click, with Shift the range, with Ctrl a toggle; on blank
   space, without Shift or Ctrl, everything is deselected, except in
   alternative selection mode, where the marks stay (OnLeftClick).
   In alternative selection mode (upstream's single-selection list) a press
   on a row selects it alone and focuses it, with or without Shift or Ctrl,
   and upstream's OnLeftClick changes the marks: with Shift the shown items
   from the row of the last press without Shift (the first row after a
   listing; keys do not move it) to this one are marked and every other
   shown item unmarked, ".." never marked; with Ctrl this row's mark
   toggles; without either no mark changes. */
int64_t zpf_display_press(ZpfmFolder *, int64_t row, int64_t modifiers, int64_t alternative);
/* A right press on a display row, or -1 as for a left press, before the
   context menu or the drag its release or motion gives, as comctl32 takes it:
   an item not selected is selected alone and focused, a selected one keeps
   the selection and takes the focus, and blank space deselects as a left
   press does. In alternative selection mode the row is selected alone and
   focused, and no mark changes. */
int64_t zpf_display_right_press(ZpfmFolder *, int64_t row, int64_t alternative);

/* The selection band, upstream's list view marquee (RegistryUtils.cpp keeps
   Full row select off "so that clicks on other columns can start a group
   selection"): a drag that starts on blank space, and with Full row select
   off on a cell outside an item's name, after its press (zpf_display_press).
   BEGIN takes the selection as it is; each MOVE gives the display rows the
   band covers now (".." included; in any order), and the selection becomes
   the rows covered, or with Ctrl the selection it began with with the rows
   covered toggled, or with Shift that selection and the rows covered; END
   leaves it. ".." is selected when covered, never marked; the focus stays.
   Alternative selection mode has no band (a single-selection list): a frontend
   starts none. A MOVE without BEGIN, or a row past the end, is
   ZPFM_ERR_INVALID_ARG. */
#define ZPF_BAND_BEGIN INT64_C(0)
#define ZPF_BAND_MOVE INT64_C(1)
#define ZPF_BAND_END INT64_C(2)
int64_t zpf_display_band(ZpfmFolder *, int64_t phase, const int64_t *rows, int64_t count, int64_t modifiers);
/* A change the list makes to its own selection (accessibility, a
   programmatic selection), as upstream's OnItemChanged
   (PanelListNotify.cpp): rows are the display rows the list now selects
   (".." included; in any order). Outside alternative selection mode
   (alternative 0) the marks follow: a shown item is marked when its row is
   given, else unmarked, and the OS selection mirrors the marks. In it
   (alternative 1), where upstream takes no change into the marks, the OS
   selection becomes those rows and no mark changes. Either way ".." is
   selected when given, never marked; in Tree view the items hidden in
   collapsed folders keep their state; the focus and a range's anchor stay.
   A row past the end, or alternative neither 0 nor 1, is
   ZPFM_ERR_INVALID_ARG, and nothing changes. */
int64_t zpf_display_native(ZpfmFolder *, const int64_t *rows, int64_t count, int64_t alternative);

/* A size as upstream's panel shows it (ConvertSizeToString): its digits in
   groups of three with a space between them, in every language
   ("1 234 567"). A size column's display text (zpf_metadata_get) is this.
   Returns the bytes needed with the NUL; out is filled when they fit. */
int64_t zpf_display_size(uint64_t value, char *out, int64_t capacity);
/* A time as upstream's panel shows it (ConvertPropertyToShortString2): level
   0 to 4 is the Time menu's day, minute, second, 100 ns and 1 ns, capped by
   the value's own precision and tail (ZpfMetadataValue: a DOS or Unix time
   shows seconds, a FILETIME without one 7 digits); "" for a zero time; in UTC
   (utc 1) with 'Z' after it, else in local time at that time (upstream
   takes today's offset: docs/upstream-fixes.md). Buffer as above. */
int64_t zpf_display_time(uint64_t ticks, int64_t precision, int64_t tail, int64_t level, int64_t utc, char *out,
                         int64_t capacity);
/* A time's precision to 1 ns (upstream's k_PropVar_TimePrec_1ns): every level
   shows its digits, as the Time menu shows the current time. */
#define ZPF_DISPLAY_TIME_1NS INT64_C(25)
/* A row of the View menu's Time submenu, as upstream's (MyLoadMenu.cpp): the
   time now at level (0 to 4, zpf_menu_own_row's "time" rows), printed as
   zpf_display_time prints a time to 1 ns, in UTC with utc 1; the submenu's
   title is level 0's, today's date. now 0 reads the system's clock, else it
   is the time (a FILETIME). Buffer as above. */
int64_t zpf_time_menu_text(int64_t level, uint64_t now, int64_t utc, char *out, int64_t capacity);
/* What the status bar shows, as upstream's Refresh_StatusBar: the operated
   items and all items; the operated items' size, each as upstream's
   GetItemSize (0 for a folder on disk or an item without a size; overflow 1
   when the sum does not fit); and, while anything is selected (focused 1),
   the focused item's size and modification time (0 for none), the time
   shown to the second (zpf_display_time level 2). In Tree view all items
   are the shown rows, and hidden is how many of the operated items are
   hidden in collapsed folders (zpfm_tree.h; 0 elsewhere). */
typedef struct ZpfDisplayStatus {
  int64_t struct_size;
  int64_t operated;
  int64_t total;
  uint64_t operated_size;
  int64_t overflow;
  int64_t focused;
  uint64_t focused_size;
  uint64_t focused_time;
  int64_t hidden;
} ZpfDisplayStatus;
int64_t zpf_display_status(ZpfmFolder *, ZpfDisplayStatus *out);
/* The status bar's free space, a 7zpfm addition (DIVERGENCES.md): "%1
   available / %2 total" with 7-Zip's own units, its progress window's (bytes
   below 100000, then KB, MB and GB, each from 100000 of the smaller unit).
   Buffer convention as zpfm_text.h. */
int64_t zpf_display_space_text(uint64_t available, uint64_t total, ZpfTextLookup, void *, char *, int64_t);
/* Which path that line is for, read in two places, since the file system
   blocks on a hung mount and the window must not wait on it.
   zpf_space_path, where route changes, without the file system: the folder
   route shows (zpfm_navigation.h's PATH), in an archive the outer archive's
   file (ROOT), in Volumes folder's focused volume (its PATH property; empty
   with none focused). folder is the one route shows, read in Volumes only;
   empty for a route that shows nothing.
   zpf_space_existing, off the window's thread, where the space is read: the
   nearest path at or above that one that exists, links followed (a folder
   gone since it was listed gives its parent's, an archive's file gone the
   folder that held it), shorter than PATH_MAX (1,024 bytes on macOS, 4,096
   on Linux) so that the system takes it whole; empty for a path that is not
   absolute. Text-result convention (zpfm_text.h); ZPFM_ERR_NO_MEM when out
   of memory. */
struct ZpfRoute;
int64_t zpf_space_path(const struct ZpfRoute *route, ZpfmFolder *folder, char *out, int64_t capacity);
int64_t zpf_space_existing(const char *path, char *out, int64_t capacity);
/* The status bar's words around zpf_display_status's numbers, as upstream's
   Refresh_StatusBar words them. ZPF_DISPLAY_STATUS_COUNT: "%1 / %2 object(s)
   selected", the operated items of all; while any of them are hidden in
   collapsed folders (Tree view), two spaces and "Selected items in collapsed
   folders: {0}" after it; then, when notice is not empty (NULL for none), two
   spaces and notice (a refresh's notice beside the count). warning, when not
   empty (NULL for none), is said in the count's place: a refresh's warning,
   or why the status could not be read. status NULL is a panel that shows
   nothing: "0 / 0 object(s) selected". ZPF_DISPLAY_STATUS_SIZE: the operated
   items' size, as zpf_display_size; "Unavailable" when their sum does not fit
   (overflow), empty with none operated or status NULL. A frontend may fill
   status itself (struct_size set). Buffer convention as zpfm_text.h;
   ZPFM_ERR_INVALID_ARG for another part or a struct of another size. */
#define ZPF_DISPLAY_STATUS_COUNT INT64_C(0)
#define ZPF_DISPLAY_STATUS_SIZE INT64_C(1)
int64_t zpf_display_status_text(const ZpfDisplayStatus *status, int64_t part, const char *warning,
                                const char *notice, ZpfTextLookup, void *, char *, int64_t);
#ifdef __cplusplus
}
#endif
#endif
