#ifndef ZPFM_TRANSFER_TARGET_H
#define ZPFM_TRANSFER_TARGET_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* The Copy and Move dialog's destination, read as upstream's file manager
   reads it (App.cpp, OnCopy), at ZPF_TRANSFER_TARGET_ABI_VERSION below. Both
   frontends classify the typed text here, before any progress window:
   - UNSUPPORTED: nothing typed, no folder a relative path could resolve
     against, or a path in a nested archive's private copy, which changes
     only through its level (zpfm_operation_identity.h); the frontend says
     "Operation is not supported.";
   - ITSELF: the source folder itself, or the one selected item; the frontend
     says "Cannot copy files onto itself";
   - INSIDE: a selected folder, or a path inside one; the frontend says
     "Cannot copy folder onto itself : <path>" ("Cannot move ..." for a move;
     upstream swaps the two). Nothing is copied: upstream copies the items
     before that folder first (DIVERGENCES.md);
   - OTHER_PANEL: the other panel's folder, or a path below it inside the
     archive that panel shows; the frontend uses that panel, an archive view
     too, and the run goes to the folder below through that view
     (zpfm_transfer_run.h);
   - FOLDER: the items go into this filesystem folder, made (with its missing
     parents) by zpf_transfer_target_make;
   - NAME: one filesystem item becomes this path (no trailing '/'); its folder
     is made by zpf_transfer_target_make (ZPFM_TRANSFER_TO_NAME). An existing
     file there is replaced after the transfer asks, as upstream's;
   - ARCHIVE: a path inside an existing file, or at one for several items or
     with a trailing '/', the archive to copy into. Upstream makes folders for
     it and fails; 7zpfm opens the archive (DIVERGENCES.md).
   A relative path resolves against the source folder, "." and ".." by name.
   Items from an archive view always go into a folder, as upstream extracts
   them. */
#define ZPF_TRANSFER_TARGET_ABI_VERSION INT64_C(3)
#define ZPF_TARGET_UNSUPPORTED INT64_C(1)
#define ZPF_TARGET_ITSELF INT64_C(2)
#define ZPF_TARGET_OTHER_PANEL INT64_C(3)
#define ZPF_TARGET_FOLDER INT64_C(4)
#define ZPF_TARGET_NAME INT64_C(5)
#define ZPF_TARGET_ARCHIVE INT64_C(6)
#define ZPF_TARGET_INSIDE INT64_C(7)
typedef struct ZpfTransferTarget {
  int64_t struct_size;
  const char *text;   /* as typed, UTF-8 */
  const char *source; /* the source panel's folder; absolute, may lie inside an archive */
  const char *other;  /* the other panel's folder as it shows it; NULL with one panel */
  const char *const *items; /* the selected items' names, relative to source */
  int64_t count;            /* how many items are selected (at least 1) */
  int64_t filesystem; /* 1 when the items are in a filesystem folder */
} ZpfTransferTarget;
int64_t zpf_transfer_target_abi_version(void);
/* Sets *kind and writes the destination's absolute path (no trailing '/')
   into out. Returns the bytes the path needs, including its NUL (copied only
   when capacity allows; a frontend retries with that size), or
   ZPFM_ERR_INVALID_ARG. UNSUPPORTED writes an empty path. */
int64_t zpf_transfer_target(const ZpfTransferTarget *target, int64_t *kind, char *out, int64_t capacity);
/* Makes the folder a FOLDER target names, or a NAME target's parent folder,
   with any missing parents, as upstream's CreateComplexDir. Returns ZPFM_OK,
   or why a folder could not be made, the system's reason: ZPFM_ERR_ACCESS,
   ZPFM_ERR_NO_SPACE, ZPFM_ERR_TOO_LARGE, ZPFM_ERR_EXISTS (a file in the way),
   ZPFM_ERR_NAME_TOO_LONG, ZPFM_ERR_IO, ZPFM_ERR_TOO_MANY_FILES (a descriptor
   limit), ZPFM_ERR_WRITE (any other), or ZPFM_ERR_NO_MEM (the path's copies,
   or what is in the way examined, out of memory; the frontends' Copy dialog
   takes the fatal exit). Other kinds, and a path that is not absolute, are
   ZPFM_ERR_INVALID_ARG. */
int64_t zpf_transfer_target_make(int64_t kind, const char *path);
/* The destination a one-panel Copy or Move offers: the panel's folder reduced
   to the nearest folder that exists (an archive view's folder to the one that
   holds the archive), with a trailing '/', as upstream offers it. A virtual
   folder (no absolute path) offers nothing. Returns the bytes needed,
   including the NUL, or ZPFM_ERR_INVALID_ARG. */
int64_t zpf_transfer_target_offer(const char *folder, char *out, int64_t capacity);
/* A drop of files, as upstream's CDropTarget decides it (PanelDrag.cpp
   GetEffect, PositionCursor and Drop). The request says where the drop is
   and what is dropped:
   - target: what the panel the drop goes to shows: ZPF_DROP_ON_FOLDER a
     folder on disk, ZPF_DROP_ON_ARCHIVE an archive view, ZPF_DROP_ON_VOLUMES
     Volumes. On the window outside the panels the panel is
     zpf_transfer_drop_panel's: the focused one, or during 7zpfm's own drag
     the other one (upstream's TargetPanelIndex);
   - window: 1 outside the panels (the toolbar, the gap between the panels);
     a panel's path box and status bar belong to the panel;
   - folder_row: 1 over a folder's row in a folder on disk, or a volume's in
     Volumes (upstream's highlighted folder or drive);
   - own: 1 for a drag 7zpfm started, in this window or another (upstream's
     7-Zip source); 0 for another program's;
   - source_panel: 1 when the panel the drop goes to is the one this
     process's own drag came from (upstream's SrcPanelIndex);
   - right: 1 for a drag 7zpfm started with the right mouse button;
   - key, allowed and same_volume: zpf_transfer_drop_key's key, the effects
     the drag's source allows (ZPF_DROP_ALLOW_*), and whether every item is
     on the destination's filesystem (zpf_transfer_same_volume; 0 elsewhere).
   Returns ZPF_DROP_* bits, the same while the drag moves (the pointer shows
   a move for MOVE, else a copy) and at the drop, or ZPFM_ERR_INVALID_ARG:
   - REFUSE: no drop: over the panel this process's own drag came from, its
     list or the rest of it ("we don't allow to drop to source panel",
     PositionCursor; on the window outside the panels it takes the drop), a
     link key, nothing the source allows, or Volumes outside a volume's row
     (upstream asks and then fails there);
   - MENU, for a right-button drag, with the items to offer in this order,
     then Cancel (upstream's Drag_OnContextMenu): MENU_COPY and MENU_MOVE onto
     a folder on disk or a volume's row, MENU_COPY_TO alone onto an archive
     view (or the window when its panel shows one), and MENU_ADD onto
     anything else; zpf_transfer_drop_choice gives what the item chosen does;
   - ADD: Add to Archive opens for the dropped files, the archive proposed in
     zpf_transfer_drop_folder's folder with zpf_archive_default_name's name:
     a drop on the window, and another program's files onto a folder on disk
     or a volume's row;
   - CONFIRM: a copy into the archive view's current folder after "Confirm
     File Copy" (zpf_transfer_drop_text; Yes, No, Cancel; only Yes copies);
   - else a copy, or a move with MOVE, into the folder row's folder with
     TO_ROW, else the panel's: a key the source allows decides; with none, a
     move when the source allows one and same_volume, else a copy. */
#define ZPF_DROP_MOVE INT64_C(1)
#define ZPF_DROP_TO_ROW INT64_C(2)
#define ZPF_DROP_CONFIRM INT64_C(4)
#define ZPF_DROP_REFUSE INT64_C(8)
#define ZPF_DROP_ADD INT64_C(16)
#define ZPF_DROP_MENU INT64_C(32)
#define ZPF_DROP_MENU_COPY INT64_C(64)
#define ZPF_DROP_MENU_MOVE INT64_C(128)
#define ZPF_DROP_MENU_COPY_TO INT64_C(256)
#define ZPF_DROP_MENU_ADD INT64_C(512)
#define ZPF_DROP_KEY_NONE INT64_C(0)
#define ZPF_DROP_KEY_COPY INT64_C(1)
#define ZPF_DROP_KEY_MOVE INT64_C(2)
#define ZPF_DROP_KEY_LINK INT64_C(3)
#define ZPF_DROP_ALLOW_COPY INT64_C(1)
#define ZPF_DROP_ALLOW_MOVE INT64_C(2)
#define ZPF_DROP_ON_FOLDER INT64_C(0)
#define ZPF_DROP_ON_ARCHIVE INT64_C(1)
#define ZPF_DROP_ON_VOLUMES INT64_C(2)
typedef struct ZpfDropRequest {
  int64_t struct_size;
  int64_t target;
  int64_t window;
  int64_t folder_row;
  int64_t own;
  int64_t right;
  int64_t key;
  int64_t allowed;
  int64_t same_volume;
  int64_t source_panel;
} ZpfDropRequest;
int64_t zpf_transfer_drop(const ZpfDropRequest *request);
/* The panel a drop on the window outside the panels goes to (upstream's
   TargetPanelIndex: App.cpp's SetFocusedPanel, DragBegin and DragEnd): the
   focused one, or during this process's own drag from a panel of this window
   the other one when both show, else that one. focused is the focused
   panel's index, source the panel's the drag came from, 0 or 1, or
   ZPF_DROP_NO_PANEL for any other drag; two 1 when both panels show. Returns
   the panel's index, or ZPFM_ERR_INVALID_ARG. What follows the decision is
   the drop's plan ("ZPF_DROP", commands/zpfm_command_plan.h). */
#define ZPF_DROP_NO_PANEL INT64_C(2)
int64_t zpf_transfer_drop_panel(int64_t focused, int64_t source, int64_t two);
/* What the drop menu's item (one MENU_* bit; 0 for Cancel) does, as the bits
   of a drop without the menu: MENU_COPY a copy and MENU_MOVE a move (into the
   row's folder with TO_ROW), MENU_COPY_TO CONFIRM, MENU_ADD ADD, Cancel
   REFUSE. ZPFM_ERR_INVALID_ARG for an item the request's menu does not offer. */
int64_t zpf_transfer_drop_choice(const ZpfDropRequest *request, int64_t item);
/* A drop menu item's words (MENU_* bit, 0 for Cancel), as upstream's: "Copy",
   "Move", "Copy to: <Archive>", "Add to archive...", "Cancel". Buffer
   convention of zpfm_text.h. */
int64_t zpf_transfer_drop_menu_text(int64_t item, ZpfTextLookup lookup, void *user, char *out,
                                    int64_t capacity);
/* The folder Add to Archive proposes for a drop that makes an archive
   (upstream's CompressDropFiles): folder, the drop's folder on disk (a
   folder row's, the panel's, or on the window the panel's when it shows a
   folder on disk; NULL or empty when there is none); else the folder of the
   first dropped path, first; for one in the temporary folder ($TMPDIR, /tmp
   or temporary, the frontend's scratch store; may be NULL), compared as given
   and as reached through links, the home folder, where upstream proposes
   C:\. Returns the bytes the path needs (no trailing '/' but for "/"),
   including its NUL, ZPFM_ERR_NO_MEM or ZPFM_ERR_INVALID_ARG. */
int64_t zpf_transfer_drop_folder(const char *folder, const char *first, const char *temporary, char *out,
                                 int64_t capacity);
/* The key a drop is made with, from the modifiers held (upstream's
   GetEffect_ForKeys, PanelDrag.cpp): copy alone COPY, move alone MOVE, copy
   and move LINK, link alone LINK; link with copy or with move NONE (the
   default effect). Each frontend passes its own modifiers for upstream's
   Ctrl (copy), Shift (move) and Alt (link), 1 when held. */
int64_t zpf_transfer_drop_key(int64_t copy, int64_t move, int64_t link);
#ifdef __cplusplus
}
#endif
#endif
