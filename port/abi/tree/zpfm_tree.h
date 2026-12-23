/* Tree view: a list mode of 7zpfm's own (ZPF_LIST_MODE_TREE,
   zpfm_view.h) in which folders expand and collapse in place, so that items
   at any depth below the panel's folder can be selected for one command.
   Details' columns and sort, the tree in Name. Internal static seam; the
   frozen dynamic ABI is unchanged.

   A folder in Tree view is listed as Flat View lists it, limited to what is
   expanded: its items are named by their paths below the panel's folder, so
   every command takes them as it takes Flat View's (zpfm_flat.h), but Delete
   in an archive, which takes a folder with what is in it. What expands: a folder on disk
   (not a link to one) and a folder inside an archive; not an archive file, a
   link, or Volumes, which Tree view lists as Details. An item is shown when
   every folder above it is expanded. The display's rows are the shown items
   (zpf_display_rows, zpfm_folder_get_order), each folder's rows sorted among
   themselves by the view's sort, folders first, below the folder's row;
   upstream's ".." row stays first, above the tree.

   Selection at depth (zpfm.h's selection, zpfm_display.h):
   - a row is shown selected as in Details, when it is selected itself:
     selecting a folder selects none of the rows in it;
   - an item inside a selected folder is not operated on again: the folder
     covers it (ZPFM_SEL_OPERATED leaves it out; with nothing selected,
     ZPFM_SEL_OPERATED_SMART is the items at the top);
   - selected items stay selected when their folder collapses, as hidden
     items, and are operated on: ZpfDisplayStatus.hidden counts them, and a
     command that removes items asks first (zpf_tree_question);
   - Select All, Deselect All (and a press on blank space), Invert, a mask
     and Select by Type act on the shown rows; hidden items keep their state.
     A click, a move and a range replace the selection, hidden items too.
   Use a tree and its panel's folders from the panel's thread. */
#ifndef ZPFM_TREE_H
#define ZPFM_TREE_H
#include "../zpfm.h"
#include "../display/zpfm_display.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_TREE_ABI_VERSION INT64_C(1)
int64_t zpf_tree_abi_version(void);

/* A panel's expansions, remembered for the session per folder (its
   location, the route's PATH): coming back to a folder by any way, or
   listing it again (Refresh), shows the folders expanded as they were.
   Nothing is saved across starts. The most recent 64 locations are kept. */
typedef struct ZpfTree ZpfTree;
int64_t zpf_tree_new(ZpfTree **out);
void zpf_tree_free(ZpfTree *);

/* Lists folder, which the panel has just opened at location (the route's
   PATH, ZPF_ROUTE_PATH) and not in Flat View, as Tree view shows it: the
   folders the tree remembers expanded there are listed too, and so are the
   collapsed folders that hold names state marks (state as zpf_display_save
   kept it before a refresh; NULL for none), so that those items stay
   selected, hidden. Then the panel sorts it (zpf_view_open) and restores
   state (zpf_display_restore). A folder the tree remembers expanded that can
   no longer be listed is shown collapsed. cancel (may be NULL) is asked
   between entries: ZPFM_ERR_ABORTED. On any failure folder and tree are
   as they were (the location is not remembered, none is made the most
   recent and none forgotten), and a panel shows folder as Details.
   Volumes, Flat View, a folder already listed as a tree, or one another
   engine lists: ZPFM_ERR_NOT_SUPPORTED. */
int64_t zpf_tree_list(ZpfTree *, const char *location, ZpfmFolder *folder, const ZpfDisplayState *state,
                      int64_t (*cancel)(void *), void *cancel_data);

/* One item of a folder listed as a tree: its folder's item (-1 at the top),
   its depth (0 at the top), its flags, and the shown items one level below
   it (zpf_tree_child; 0 unless it is expanded). */
#define ZPF_TREE_EXPANDABLE INT64_C(0x1) /* a folder that expands: the toolkit's indicator */
#define ZPF_TREE_EXPANDED INT64_C(0x2)   /* expanded: the items in it are listed */
#define ZPF_TREE_SHOWN INT64_C(0x10)     /* every folder above it is expanded */
typedef struct ZpfTreeItem {
  int64_t struct_size;
  int64_t parent;
  int64_t depth;
  int64_t flags;
  int64_t children;
} ZpfTreeItem;
/* ZPFM_ERR_INVALID_ARG for an item out of range; ZPFM_ERR_NOT_SUPPORTED
   for a folder not listed as a tree. */
int64_t zpf_tree_item(ZpfmFolder *, int64_t item, ZpfTreeItem *out);
/* The index-th shown item one level below item (-1: the top), in display
   order. ZPFM_ERR_INVALID_ARG past the last. */
int64_t zpf_tree_child(ZpfmFolder *, int64_t item, int64_t index, int64_t *child);

/* Expands item, a shown folder that expands: ONE lists what is in it (its
   folders expanded as they were when it was collapsed); ALL (Expand All,
   and Alt-click on the indicator) lists everything below it, expanded, as
   Flat View lists a folder, asking cancel between entries
   (ZPFM_ERR_ABORTED). An expanded folder is listed again. Folders that
   cannot be listed below it stay collapsed (ALL), but a folder that cannot
   be listed itself fails with its reason (ZPFM_ERR_ACCESS, ...). The
   selection, focus and anchor stay on the items they were on; items of the
   folder listed again keep theirs by name. The tree remembers it. On any
   failure folder and tree are as they were. Items listed again keep their
   selection by their path on disk, by their place in an archive. An item
   that does not expand (a file, a link, an archive), or is hidden:
   ZPFM_ERR_NOT_SUPPORTED. */
#define ZPF_TREE_ONE INT64_C(0)
#define ZPF_TREE_ALL INT64_C(1)
int64_t zpf_tree_expand(ZpfTree *, ZpfmFolder *, int64_t item, int64_t how, int64_t (*cancel)(void *),
                        void *cancel_data);
/* Collapses item, a shown folder: ONE hides what is in it, which the tree
   keeps expanded as it was, for the next expansion; ALL (Collapse All)
   collapses everything below it too. Nothing is listed. Selected items in
   it stay selected, hidden; the focus or anchor in it moves to item. A
   folder that is not expanded: no change, except that ALL forgets what the
   tree remembers expanded below it. */
int64_t zpf_tree_collapse(ZpfTree *, ZpfmFolder *, int64_t item, int64_t how);

/* Left and Right on the list in Tree view, as a native tree takes them
   (swapped right to left, geometry->rtl): Right on a collapsed folder
   expands it (as zpf_tree_expand ONE), on an expanded one moves to its first
   row; Left on an expanded folder collapses it, on anything else moves to
   its folder's row (none at the top). A move selects as zpf_display_key's
   Up and Down do with the same modifiers. Every other key goes to
   zpf_display_key. *show_row is the display row to scroll to, -1 for none.
   A folder that cannot be listed fails with its reason, nothing changed;
   cancel (may be NULL) is asked as the folder is listed, as
   zpf_tree_expand asks it. */
int64_t zpf_tree_key(ZpfTree *, ZpfmFolder *, int64_t key, int64_t modifiers, const ZpfListGeometry *,
                     int64_t *show_row, int64_t (*cancel)(void *), void *cancel_data);

/* Whether a command asks about hidden items first: those that remove the
   items they act on, "IDM_DELETE" (Delete, to the Trash or
   not), "IDM_MOVE_TO", "IDM_EDIT_CUT" (Cut, then Paste), "ZPF_DROP_MOVE" (a
   drag that moves) and "ZPF_ADD_DELETE_AFTER" (Add with Delete files after
   compression), on disk and in an archive. *hidden gets the operated items
   that are hidden, 0 when there is no question: then, and for every other
   command, the command acts on every operated item. The question
   (zpf_tree_question_text): Yes acts on all of them, No on the shown ones
   (ZPF_SEL_OPERATED_SHOWN; when none is shown, on none, as Cancel), Cancel
   on none. ZPFM_ERR_INVALID_ARG for any other symbol. A folder not listed
   as a tree: 0. */
int64_t zpf_tree_question(ZpfmFolder *, const char *symbol, int64_t *hidden);
/* Its words, in the lookup's: "Selected items in collapsed folders: {0}"
   and "Include them?" on a line of its own. Text-result convention
   (zpfm_text.h). */
int64_t zpf_tree_question_text(int64_t hidden, ZpfTextLookup lookup, void *user, char *out,
                               int64_t capacity);

/* The folders on disk Auto Refresh watches besides the panel's folder, as
   7zpfm does in Flat View (DIVERGENCES.md): in Flat View every listed
   folder, in Tree view every shown folder that is expanded; by depth, the
   nearest the top first, then name by name, each by its bytes; each its
   path below the panel's folder. A frontend watches as many as its system
   allows (Linux: the first 1,000, saying so past them). None in an
   archive or Volumes. The strings are the list's until it is freed. */
typedef struct ZpfWatchList ZpfWatchList;
int64_t zpf_watch_subfolders(ZpfmFolder *, ZpfWatchList **out);
int64_t zpf_watch_count(const ZpfWatchList *);
/* ZPFM_OK, or ZPFM_ERR_INVALID_ARG for an index out of range. */
int64_t zpf_watch_entry(const ZpfWatchList *, int64_t index, const char **path);
void zpf_watch_free(ZpfWatchList *);
#ifdef __cplusplus
}
#endif
#endif
