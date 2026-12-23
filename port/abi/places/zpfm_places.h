/* Additive internal static contract; the frozen public places ABI is unchanged. */
#ifndef ZPFM_PLACES_H
#define ZPFM_PLACES_H
#include "../zpfm.h"
#include "../extract/zpfm_extract.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_PLACES_ABI_VERSION INT64_C(1)
int64_t zpf_places_abi_version(void);
/* Persist the path a panel shows (zpf_route_text, ZPF_ROUTE_PATH), as
   upstream's bookmarks and history keep it, never a worker folder's private
   path. Same UTF-8/4096-byte bounds, atomic rollback and shared store as
   public places. kind BOOKMARKS: index 0..9, written at once; kind HISTORY:
   index -1 inserts newest first into Folders History as the process keeps
   it, written only by zpf_places_history_save, and a path longer than 4096
   bytes is not kept (ZPFM_OK), as the dialogs' lists keep none; a bookmark
   of one is refused, ZPFM_ERR_LONG_PATH (one that is not UTF-8,
   ZPFM_ERR_INVALID_ARG). An entry an earlier build saved as a
   zpfm:place: route is kept byte-exactly and refused when opened
   (zpf_route_open). */
int64_t zpf_places_save(ZpfmCtx *, int64_t kind, int64_t index, const char *identity);
/* Folders History as the process keeps it, as upstream's CFolderHistory: read
   from the store once, changed by each visit (zpf_places_save,
   zpfm_history_visit) and by the Folders History window's OK
   (zpfm_history_replace), and saved by this call, which each frontend makes
   at Exit beside its other saves, as upstream's CApp::Save; a session that
   ends without Exit keeps none of its changes. A history never read, or
   unchanged since it was read or last saved, writes nothing. Returns ZPFM_OK
   or the store's write failure (the context's message says it), which the
   frontends pass over as their other saves at Exit. */
int64_t zpf_places_history_save(ZpfmCtx *);
/* A stored place as the Favorites menu shows it (MyLoadMenu.cpp): a path
   longer than 100 UTF-16 units keeps its first and last 50, joined by
   " ... "; "-" when it is empty; a tab, CR or LF as "\t", "\r", "\n" (shown
   as plain text). *kind says what it names: a PATH, VOLUMES (the volume
   list, captioned "Volumes" in the lookup's words) or UNAVAILABLE (a route
   an earlier build saved, which does not open: "Unavailable saved location").
   The history dialog lists a PATH whole, as upstream's. Returns the bytes
   needed with the NUL; out is filled when they fit. */
#define ZPF_PLACE_PATH INT64_C(0)
#define ZPF_PLACE_VOLUMES INT64_C(1)
#define ZPF_PLACE_UNAVAILABLE INT64_C(2)
int64_t zpf_places_caption(const char *stored, int64_t *kind, ZpfTextLookup lookup, void *user, char *out,
    int64_t capacity);
/* The Favorites menu's rows below upstream's layout, as upstream fills them
   as the menu opens (MyLoadMenu.cpp), for index 0 to ZPFM_BOOKMARK_COUNT - 1:
   row SET, in the "Add folder to Favorites as" submenu
   (IDM_ADD_TO_FAVORITES), keeps the panel's folder as bookmark index,
   worded "Bookmark" in the lookup's words, a space and the digit; row OPEN,
   after the menu's separator, opens it, worded as zpf_places_caption words
   stored, the bookmark as kept (NULL for SET). *key is the row's key as a
   menu hint writes it, "Alt+Shift+" or "Alt+" and the digit (static): upstream's
   keys, Alt or the right-hand Ctrl with a digit, Shift to keep (PanelKey.cpp).
   Text-result convention; NOT_FOUND past the last index. */
#define ZPF_PLACES_MENU_SET INT64_C(0)
#define ZPF_PLACES_MENU_OPEN INT64_C(1)
int64_t zpf_places_menu_row(int64_t row, int64_t index, const char *stored, const char **key,
    ZpfTextLookup lookup, void *user, char *out, int64_t capacity);

/* The path histories of upstream's dialogs, newest first, in upstream's
   values (string lists, zpfm_settings.h):
   - COPY: FM/CopyHistory, the Copy and Move dialog's list (App.cpp OnCopy,
     CopyDialog.cpp): every entry;
   - ARCHIVE: Compression/ArcHistory, the Add dialog's archive list
     (CompressDialog.cpp): the first 20;
   - EXTRACT: Extraction/PathHistory, the Extract dialog's folder list
     (ExtractDialog.cpp): the first 16, in an archive's view too.
   Load reads the history; count and entry give what the dialog lists (an
   entry is borrowed until the history is freed; NULL past the end). A
   history that is absent or cannot be read is empty, as upstream's dialogs
   then list nothing, and text after the last NUL is no entry; load returns
   ZPFM_OK, or ZPFM_ERR_NO_MEM when it could not be read for want of memory.
   get and set are the store's (zpf_extract_load). */
#define ZPF_HISTORY_COPY INT64_C(1)
#define ZPF_HISTORY_ARCHIVE INT64_C(2)
#define ZPF_HISTORY_EXTRACT INT64_C(3)
typedef struct ZpfHistory ZpfHistory;
int64_t zpf_history_load(ZpfExtractSettingsGet get, int64_t which, ZpfHistory **out);
int64_t zpf_history_count(const ZpfHistory *);
const char *zpf_history_entry(const ZpfHistory *, int64_t index);
void zpf_history_free(ZpfHistory *);
/* What the dialog's OK puts first and saves at once, as upstream saves it;
   history is the one the dialog read, of its kind. Letter case aside, an
   entry names the same as another as upstream's IsEqualTo_NoCase compares
   them.
   - copy: once the destination is read (zpf_transfer_target, target and its
     kind and path) and its folders are made, before anything is copied: one
     item's path as typed (a new name, or a folder typed without '/'),
     otherwise a folder with a trailing '/'; the entries read follow, but
     those naming the same as it, and 20 are kept
     (AddUniqueStringToHeadOfList);
   - archive: once OK's checks have passed (zpf_compress_check), the name as
     typed, trimmed of spaces, tabs and line feeds, made absolute against
     folder (zpf_navigation_absolute), without the extension the archive
     gets; then each entry read unless it names the same as one before it,
     up to 20;
   - extract: at OK, the folder as typed, trimmed, with a trailing '/', and
     unless name is NULL (no separate folder) the name, trimmed, and '/';
     then each entry listed, trimmed, unless it names the same as one before
     it, but the one picked from the list (picked, its index, or -1). An
     entry counts as picked while directory is that entry; with none picked,
     the last one is left out when 16 are listed.
   A list is kept to what fits in 16 KiB of UTF-16, the oldest entries left
   out, so the histories cannot fill the settings file.
   Returns ZPFM_OK or the store's reason, which the frontends ignore, as
   upstream ignores its saves; ZPFM_ERR_INVALID_ARG, nothing saved, for an
   entry that is not UTF-8 or is longer than 4096 bytes. */
struct ZpfTransferTarget;
int64_t zpf_history_save_copy(ZpfExtractSettingsSet set, const ZpfHistory *history,
    const struct ZpfTransferTarget *target, int64_t kind, const char *path);
int64_t zpf_history_save_archive(ZpfExtractSettingsSet set, const ZpfHistory *history, const char *folder,
    const char *name);
int64_t zpf_history_save_extract(ZpfExtractSettingsSet set, const ZpfHistory *history,
    const char *directory, const char *name, int64_t picked);
#ifdef __cplusplus
}
#endif
#endif
