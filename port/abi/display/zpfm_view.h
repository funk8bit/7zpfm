/* A panel's view, as upstream's file manager keeps it (ViewSettings.cpp,
   PanelItems.cpp, PanelSort.cpp): its columns and sort, remembered per folder
   type; the list modes of both panels; the toolbars. Internal static seam;
   the frozen dynamic ABI is unchanged. */
#ifndef ZPFM_VIEW_H
#define ZPFM_VIEW_H
#include "../zpfm.h"
#include "../extract/zpfm_extract.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_VIEW_ABI_VERSION INT64_C(1)
int64_t zpf_view_abi_version(void);

/* Columns and sort. One view per panel, as upstream's CPanel holds its
   _listViewInfo for the folder type shown (kpidType: FSFolder, FSDrives for
   Volumes, 7-Zip.<format> in an archive). The type's record,
   FM/Columns/<type> (upstream's layout: version, sort, direction, then each
   column's property, shown and width, the shown ones in their order), is
   shared by both panels through the store: a panel reads it when it moves to
   a folder of another type, and keeps its own state while it stays within
   one, as upstream reads it only for a new type. A change made in the panel
   (zpf_view_toggle, zpf_view_arrange, zpf_view_sort) is saved at once; moving
   and reading never write, so a record of another version is left as it is.
   Use a view from the thread that uses its panel's folders. */
typedef struct ZpfView ZpfView;
/* A column: id is the metadata id (zpfm_metadata.h; a raw property's id is
   ZPF_META_RAW_BASE plus its property, stored as the property alone, as
   upstream stores it). width is in the toolkit's logical pixels, 1 to
   32768. */
typedef struct ZpfViewColumn {
  int64_t id;
  int64_t visible;
  int64_t width;
} ZpfViewColumn;
/* A view that shows nothing yet. */
int64_t zpf_view_new(ZpfView **out);
void zpf_view_free(ZpfView *);
/* The view for folder, about to be shown in the panel whose view is current
   (NULL, or one that shows nothing, for a panel's first folder), as upstream's
   InitColumns: current is unchanged, and the panel takes *out with the folder
   (freeing current) or frees it when the move fails. For a folder of
   another type the type's record is read: its sort and direction (with none,
   Name ascending, or for Volumes the order they are listed in, as upstream's
   drives), and its columns. Of the same type, current's columns and sort
   carry over. The folder's columns (its metadata columns, without IsDir)
   then take the record's shown, width and order: the shown ones first, in
   the record's order (Name always shown), then the shown-by-default ones the
   record does not name, then the rest; a record entry the folder lacks is
   ignored. Shown by default: every column, except, on disk, Accessed,
   Changed, Attributes, Packed Size, iNode and Links as upstream, and the
   columns upstream's folders do not have (Path, Extension, Mode, the
   owner's ids, Symbolic Link and the device numbers; Path for Volumes).
   Widths default to 160 for Name, 100 for the rest. folder is sorted by the
   view's sort; a sort the folder cannot give compares items equal, so they
   keep Name's order, as upstream's. A store that cannot be read is no record.
   Out of memory for the view, the folder's type, its columns or the type's
   record ends the process at the fatal exit (core/os/fatal_exit.hpp): they
   are small and read outside any operation. A sort that fails fails the open,
   ZPFM_ERR_NO_MEM when the sort, sized by the folder's items, runs out of
   memory: the panel refuses the move and goes on. */
int64_t zpf_view_open(const ZpfView *current, ZpfmFolder *folder, ZpfView **out);
/* The folder's columns: the shown ones first, in the order shown, then the
   hidden ones in the folder's order (the record upstream saves). count gets
   the number; min(count, capacity) are written. */
int64_t zpf_view_columns(const ZpfView *, ZpfViewColumn *columns, int64_t capacity, int64_t *count);
/* The column menu's choice, as upstream's ShowColumnsContextMenu: a hidden
   column is shown after the last shown one; a shown one is hidden, and when
   the panel was sorted by it, the sort becomes Name ascending; folder keeps
   its order until the panel lists it again (zpf_view_open), as upstream's
   rows do. Name cannot be hidden (ZPFM_ERR_INVALID_ARG), nor a column the
   folder lacks. *saved
   (may be NULL) gets ZPFM_OK, or the store's failure: the change still holds
   for the panel, which says the failure, but ends at its fatal exit for
   ZPFM_ERR_NO_MEM (a display setting saved outside any operation). Returns
   ZPFM_OK, or the failure that left the view as it was. */
int64_t zpf_view_toggle(ZpfView *, ZpfmFolder *folder, int64_t id, int64_t *saved);
/* The shown columns as the panel shows them now, after a column was resized
   or dragged: their order and widths (as upstream's SaveListViewInfo reads
   them from the list). shown names exactly the shown columns, each once
   (else ZPFM_ERR_INVALID_ARG); visible is ignored. *saved as for toggle. */
int64_t zpf_view_arrange(ZpfView *, const ZpfViewColumn *shown, int64_t count, int64_t *saved);
/* Sorts folder by column id, as upstream's SortItemsWithPropID (a column
   header and the View menu): ascending ZPFM_SORT_ASC or ZPFM_SORT_DESC, or
   ZPFM_SORT_DEFAULT, which reverses the direction of the column sorted by,
   and starts another one ascending, except Size, Packed Size, Created,
   Accessed and Modified, which start descending. id may be any sortable
   column of the folder, ZPF_META_Name or ZPF_META_Extension (taken from the
   names), or ZPF_META_NoProperty: the order the folder lists them in.
   *saved as for toggle. */
int64_t zpf_view_sort(ZpfView *, ZpfmFolder *folder, int64_t id, int64_t ascending, int64_t *saved);
/* The column sorted by (a metadata id, ZPF_META_NoProperty for none) and its
   direction (ZPFM_SORT_ASC or ZPFM_SORT_DESC). */
int64_t zpf_view_sort_state(const ZpfView *, int64_t *id, int64_t *ascending);

/* The list mode of both panels, upstream's FM/ListMode: 0 Large Icons,
   1 Small Icons, 2 List, 3 Details, one byte per panel; Details when absent
   or out of range (Panel.cpp). 7zpfm adds 4, Tree view (tree/zpfm_tree.h),
   which upstream and older 7zpfm read as Details. Saved at close. get and
   set are the store's (zpf_extract_load). Load fills the default for a value
   that is absent or cannot be read, and returns ZPFM_OK or the read's failure
   (NO_MEM among them), which the panel says (ZPF_SETTINGS_FAILED_PANEL,
   options/zpfm_options.h). */
#define ZPF_LIST_MODE_LARGE_ICONS INT64_C(0)
#define ZPF_LIST_MODE_SMALL_ICONS INT64_C(1)
#define ZPF_LIST_MODE_LIST INT64_C(2)
#define ZPF_LIST_MODE_DETAILS INT64_C(3)
#define ZPF_LIST_MODE_TREE INT64_C(4)
int64_t zpf_list_modes_load(ZpfExtractSettingsGet get, int64_t modes[2]);
int64_t zpf_list_modes_save(ZpfExtractSettingsSet set, const int64_t modes[2]);
/* Whether Flat View applies in a list mode: not in Tree view, where its
   View menu entry is disabled and the panel opens folders with the route
   request's flat and flat_archive 0; its settings are kept for the other
   modes. 1 or 0; ZPFM_ERR_INVALID_ARG for a mode out of range. */
int64_t zpf_list_mode_flat(int64_t mode);
/* The toolbars, upstream's FM/Toolbars (App.h): each 0 or 1. With nothing
   saved (upstream's bit 31), both toolbars, with text, small buttons. Saved
   at each change, as upstream's SaveToolbarChanges. Load as list modes. */
typedef struct ZpfToolbars {
  int64_t archive;  /* the Archive toolbar: Add, Extract, Test */
  int64_t standard; /* the Standard toolbar: Copy, Move, Delete, Info */
  int64_t large;    /* large buttons */
  int64_t text;     /* button text */
} ZpfToolbars;
int64_t zpf_toolbars_load(ZpfExtractSettingsGet get, ZpfToolbars *out);
int64_t zpf_toolbars_save(ZpfExtractSettingsSet set, const ZpfToolbars *toolbars);
#ifdef __cplusplus
}
#endif
#endif
