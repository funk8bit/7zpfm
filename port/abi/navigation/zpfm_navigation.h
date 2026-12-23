/* Additive internal static contract; the frozen public ABI is unchanged. */
#ifndef ZPFM_NAVIGATION_H
#define ZPFM_NAVIGATION_H
#include "../zpfm.h"
#include "../extract/zpfm_extract.h"
#include "../archive/zpfm_operation_identity.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_NAVIGATION_ABI_VERSION INT64_C(3)
int64_t zpf_navigation_abi_version(void);
/* Opens a path the user gave as upstream's file manager binds a panel to one
   (CPanel::BindToPath), with callbacks as zpfm_folder_open_with_callbacks.
   NEAREST, for a typed, history, bookmark, Up or restored path: a missing tail
   is trimmed to the nearest existing folder, a folder that cannot be read
   (permission) gives way to the deepest folder all of whose parts can be
   read, as upstream binds the path a part at a time from the root, a file
   that does not open as an archive shows its folder, and inside an archive
   the deepest existing folder is shown. A cancel, a file that cannot be read and an archive that fails
   after a password was asked still fail, so that the failure is said.
   START, for the path given at startup: as NEAREST, except that a path naming
   an existing file must open as an archive. EXACT: a path the user gave,
   opened as it is or not at all. In these three the archive's members are
   named as they are, as the panel shows them; the folder's PATH property is
   the path reached, in the identity syntax (zpfm_archive.h: '%' is %25). A
   repeated '/' below a folder counts as one; right after an archive's file
   an empty part is the archive's branch of names stored with a leading '/'
   ("a.tar//abs", as the panel shows it), and anywhere else it names nothing
   (NEAREST and START stop before it). */
#define ZPF_NAVIGATION_NEAREST INT64_C(0)
#define ZPF_NAVIGATION_START INT64_C(1)
#define ZPF_NAVIGATION_EXACT INT64_C(3)
/* REFRESH, for a filesystem folder a panel shows, opened again: a folder that
   can no longer be listed (denied, gone, failing, no descriptor free) opens
   empty, as upstream's panel shows it, since its contents are no longer known;
   zpf_navigation_unlisted says why. Any other path opens strictly. */
#define ZPF_NAVIGATION_REFRESH INT64_C(2)
int64_t zpf_navigation_open(ZpfmCtx *, const char *path, int64_t mode, const ZpfmReadCallbacks *,
                            ZpfmFolder **);
/* Why a folder opened with REFRESH is empty: ZPFM_ERR_ACCESS, ZPFM_ERR_NOT_FOUND,
   ZPFM_ERR_READ or ZPFM_ERR_TOO_MANY_FILES; 0 for a folder that was listed. */
int64_t zpf_navigation_unlisted(const ZpfmFolder *folder);
/* The scenario adapters' seam, empty in the application: from then on every
   listing of folder (the same folder, however it is named) fails with error,
   an errno, as the system's refusal would (ENOMEM: out of memory); NULL
   folder lists every folder again. */
void zpf_navigation_listing_fault(const char *folder, int64_t error);
/* The absolute form of path, relative to base (an absolute folder) unless it
   is absolute itself, with "." and ".." parts and repeated separators resolved
   by name, as upstream's GetFullPath does. Returns the bytes needed, including
   the terminating NUL (a buffer too small receives an empty text), or
   ZPFM_ERR_INVALID_ARG. */
int64_t zpf_navigation_absolute(const char *base, const char *path, char *out, int64_t capacity);
/* What a start path that did not open shows, as upstream's file manager does
   before it exits: nothing after a cancel (SILENT); "Cannot open file '{0}' as
   archive" (NOT_ARCHIVE); "Cannot open encrypted archive '{0}'. Wrong
   password?" when a password was asked (ENCRYPTED), also for
   ZPFM_ERR_WRONG_PASSWORD (zpf_password_run); otherwise the
   result's own text (ERROR). password_prompts counts the questions asked. */
#define ZPF_NAVIGATION_FAILURE_SILENT INT64_C(0)
#define ZPF_NAVIGATION_FAILURE_NOT_ARCHIVE INT64_C(1)
#define ZPF_NAVIGATION_FAILURE_ENCRYPTED INT64_C(2)
#define ZPF_NAVIGATION_FAILURE_ERROR INT64_C(3)
int64_t zpf_navigation_failure(int64_t result, int64_t password_prompts);
/* That message for path, in the lookup's words: empty after a cancel, and
   for a route an earlier build saved (zpfm:place:, NOT_SUPPORTED), which
   names no path, as upstream binds such text in its root folder without a
   word; for ERROR "Cannot open %1: %2" with the result's reason, as upstream gives the
   reason (DIVERGENCES.md, more detail: the path). open_errors, the archive's
   open errors (zpf_open_errors_text) or NULL, follows on a line of its own,
   as upstream adds openRes.ErrorMessage. Text-result convention
   (zpfm_text.h). */
int64_t zpf_navigation_failure_text(int64_t result, int64_t password_prompts, const char *path,
                                    const char *open_errors, ZpfTextLookup lookup, void *user, char *out,
                                    int64_t capacity);
/* The folder panel (0 or 1) showed when 7zpfm last closed, upstream's
   FM/PanelPath<n> (ReadPanelPath, SavePanelPath): save what the panel's
   route gives as ZPF_ROUTE_RESTORE. At start the panel that takes the start
   path is the layout's current one (zpfm_layout.h); every other panel opens
   its saved folder with ZPF_NAVIGATION_NEAREST, and with nothing saved, or a
   saved folder that does not open (DIVERGENCES.md), Volumes
   (ZPFM_PATH_VOLUMES), as upstream binds its root. get and set are the
   store's (zpf_extract_load). Load: text result, ZPFM_ERR_NOT_FOUND when
   nothing is saved. */
int64_t zpf_panel_path_load(ZpfExtractSettingsGet get, int64_t panel, char *out, int64_t capacity);
int64_t zpf_panel_path_save(ZpfExtractSettingsSet set, int64_t panel, const char *path);

/* A panel's route: where it is, as upstream's panel holds it (CPanel's
   _parentFolders and its folder, PanelFolderChange.cpp): Volumes, a folder on
   disk, or a folder inside an archive. An archive is a level: the outer one a
   file on disk, opened with its type; each further one a member of the level
   above, entered from one of its folders, a private copy of that member
   (zpfm_operation_identity.h). Names are shown as they are, not in the
   identity syntax. A route is changed on one thread (adopt, leave, free): an
   open only reads it, on a worker, while the panel may read its texts but
   changes nothing, and gives a new route, which the panel adopts. Up to 128
   archives opened inside each other (ZPFM_ERR_NOT_SUPPORTED beyond). */
typedef struct ZpfRoute ZpfRoute;
/* A route that shows nothing yet. */
int64_t zpf_route_new(ZpfRoute **out);
/* Ends the holds of the route's nested levels (a panel asks about them
   first, zpf_route_leaving and zpf_route_leave), and frees it. */
void zpf_route_free(ZpfRoute *);
/* A copy of a route for the other panel to open from (Alt+Left and
   Alt+Right, as upstream's OnSetSubFolder binds that panel to a folder of
   this one): it shows what route shows and holds its nested levels until it
   is freed, so they stay while the other panel opens from it on a worker and
   adopts what it reached. Made on the thread that changes route. */
int64_t zpf_route_copy(const ZpfRoute *, ZpfRoute **out);
/* What the route shows, as the panel shows it:
   PATH: ZPFM_PATH_VOLUMES, a folder's path on disk, or, in an archive, the
   archive's path, the archives opened inside it and the folders, joined by
   '/' (upstream's _currentFolderPrefix without its last separator).
   ADDRESS: the address upstream shows: PATH and a '/' ("/" stays "/"; empty
   for Volumes, which the panel names ZPF_FRONTEND_TEXT_VOLUMES, zpfm_text.h,
   in its own words).
   PARENT: the PATH Up shows; empty where there is none.
   UP_FOCUS: the NAME Up focuses, the item it leaves (empty when none).
   ARCHIVE: the innermost archive's PATH; ROOT: the outer archive file's path
   (both empty outside archives).
   RESTORE: the folder a panel saves as its folder when 7zpfm closes
   (zpf_panel_path_save): PATH, or in an archive the folder holding the outer
   archive, as upstream's CApp::Save.
   TITLE: the main window's title as upstream's RefreshTitle sets it: ADDRESS,
   or "7zpfm" where that is empty. It is data, set as it is: a path holding
   right-to-left letters is in a left-to-right isolate (U+2066 ... U+2069).
   Returns the bytes needed, including the NUL (a buffer too small receives
   an empty text), or ZPFM_ERR_INVALID_ARG. */
#define ZPF_ROUTE_PATH INT64_C(0)
#define ZPF_ROUTE_ADDRESS INT64_C(1)
#define ZPF_ROUTE_PARENT INT64_C(2)
#define ZPF_ROUTE_UP_FOCUS INT64_C(3)
#define ZPF_ROUTE_ARCHIVE INT64_C(4)
#define ZPF_ROUTE_ROOT INT64_C(5)
#define ZPF_ROUTE_RESTORE INT64_C(6)
#define ZPF_ROUTE_TITLE INT64_C(7)
int64_t zpf_route_text(const ZpfRoute *, int64_t field, char *out, int64_t capacity);
/* The PATH of an item of the folder the route shows, by its NAME (a path in
   Flat View; in Volumes, the volume's PATH property), for a ZPF_ROUTE_GO_PATH
   request: where the other panel goes for Alt+Left and Alt+Right, as
   upstream's OnSetSubFolder binds it to the focused folder. Same return as
   zpf_route_text; ZPFM_ERR_INVALID_ARG for a route that shows nothing or an
   empty name. */
int64_t zpf_route_item_path(const ZpfRoute *, const char *name, char *out, int64_t capacity);
/* That PATH for folder's focused item, folder being the one the route shows,
   when it is a folder (in Volumes a volume, by its path); with ".." focused
   (zpf_display_parent) the route's parent; 0, with nothing written, when no
   item is focused or it is no folder: then nothing happens, as upstream.
   Otherwise as zpf_route_text, or folder's failure. */
int64_t zpf_route_focused_folder(const ZpfRoute *, ZpfmFolder *folder, char *out, int64_t capacity);
/* The path box's list, worked out each time it drops down, as upstream's
   (PanelFolderChange.cpp, CBN_DROPDOWN): the folders along the path the
   route shows, from "/" (indent 0) down to the folder shown, each indented
   one more than the one above, the archives on the way and the folders
   inside them included (the branch of names stored with a leading '/' as
   "/"); none in Volumes. Then DOCUMENTS (indent 0, when the folder exists:
   on Linux XDG_DOCUMENTS_DIR of user-dirs.dirs, as xdg-user-dir reads it,
   else Documents in the home folder), VOLUMES (indent 0) and each mounted
   VOLUME (indent 1), as upstream's Documents, Computer and its drives.
   label: the entry's text, a name as the route shows it or the volume's
   path; for DOCUMENTS and VOLUMES upstream's words ("Documents", and
   "Volumes" in Computer's place, ZPF_FRONTEND_TEXT_VOLUMES) in the catalogue
   a frontend installs (zpf_language_install, zpfm_language.h). path: what the entry
   opens, as a ZPF_ROUTE_GO_PATH request's text with
   ZPF_NAVIGATION_NEAREST. A route that shows nothing gives the roots alone.
   The strings are the list's until it is freed. Returns ZPFM_OK with *out,
   ZPFM_ERR_NO_MEM or ZPFM_ERR_INVALID_ARG. */
#define ZPF_ADDRESS_FOLDER INT64_C(0)
#define ZPF_ADDRESS_ARCHIVE INT64_C(1)
#define ZPF_ADDRESS_DOCUMENTS INT64_C(2)
#define ZPF_ADDRESS_VOLUMES INT64_C(3)
#define ZPF_ADDRESS_VOLUME INT64_C(4)
typedef struct ZpfAddressEntry {
  int64_t kind; /* ZPF_ADDRESS_* */
  int64_t indent;
  const char *label;
  const char *path;
} ZpfAddressEntry;
typedef struct ZpfAddressList ZpfAddressList;
int64_t zpf_route_address_list(const ZpfRoute *, ZpfAddressList **out);
int64_t zpf_address_list_count(const ZpfAddressList *);
/* ZPFM_OK, or ZPFM_ERR_INVALID_ARG for an index out of range. */
int64_t zpf_address_list_entry(const ZpfAddressList *, int64_t index, ZpfAddressEntry *out);
/* Why the list has no volumes (the mount table could not be read), for the
   frontend to say; ZPFM_OK when they are listed. */
int64_t zpf_address_list_volumes(const ZpfAddressList *);
void zpf_address_list_free(ZpfAddressList *);
/* The archive levels shown: 0 outside archives, 1 in an archive on disk. */
int64_t zpf_route_depth(const ZpfRoute *);
/* 1 when the folder the route shows is in Flat View, else 0. */
int64_t zpf_route_flat(const ZpfRoute *);
/* A panel's two Flat View settings, as upstream's (Panel.cpp ChangeFlatMode,
   PanelItemOpen.cpp, PanelFolderChange.cpp): one for folders on disk, one
   for archives, each 0 or 1, passed as a route request's flat and
   flat_archive. SETTING gives the one that applies where route is (NULL: on
   disk): inside an archive the archive one, else the disk one, Volumes
   included, which the menu's check shows. TOGGLE flips that one; the panel
   then shows its folder again (ZPF_ROUTE_GO_REFRESH). Returns the setting
   (SETTING, or after TOGGLE), or ZPFM_ERR_INVALID_ARG. */
typedef struct ZpfFlatView {
  int64_t disk;
  int64_t archive;
} ZpfFlatView;
#define ZPF_FLAT_VIEW_SETTING INT64_C(0)
#define ZPF_FLAT_VIEW_TOGGLE INT64_C(1)
int64_t zpf_flat_view(const ZpfRoute *route, ZpfFlatView *settings, int64_t action);
/* The archive settings of both panels, upstream's FM/FlatViewArc0 and
   FM/FlatViewArc1 (RegistryUtils.cpp): read at start, saved at close; the
   disk settings are not saved, so each start lists folders on disk as they
   are, as upstream's. get and set are the store's (zpf_extract_load). Load
   gives 0 for a value that is absent or cannot be read, and returns ZPFM_OK
   or the first read's failure, naming its key in *failed_key (a static
   string; may be NULL), which the panel says (ZPF_SETTINGS_FAILED_PANEL,
   options/zpfm_options.h); disk is left as it is. */
int64_t zpf_flat_view_load(ZpfExtractSettingsGet get, ZpfFlatView settings[2], const char **failed_key);
int64_t zpf_flat_view_save(ZpfExtractSettingsSet set, const ZpfFlatView settings[2]);
/* Where to go. PATH: text, an absolute path as the user gave it (typed,
   history, a bookmark, the start path), with reach ZPF_NAVIGATION_NEAREST,
   _START or _EXACT; with NEAREST, text that is no absolute path (empty, or
   the word the panel shows for Volumes) opens Volumes, as upstream binds it
   in the root folder; inside an archive level this route holds, the deepest
   such level whose PATH holds it is kept and its folders entered, as
   upstream's BindToPath; otherwise it opens from the disk
   (zpf_navigation_open). With a format, the path is a file on disk opened
   with that type, exactly. CHILD: text, an item's NAME in the folder shown (a
   path in Flat View; in Volumes, the volume's PATH property), folder 1 for a
   folder: a folder is entered and a file
   opened as an archive, with format ("" automatic, "*" one level, "#" the
   parser), inside an archive as a nested level. PARENT: Up. REFRESH: the
   folder shown, opened again from its sources: a folder on disk that can no
   longer be listed opens empty (ZPF_NAVIGATION_REFRESH); each archive from
   its file, a nested level from its copy, or entered again from the level
   above when its copy holds no change. flat and flat_archive: the panel's
   Flat View for folders on disk and for archives, as upstream's
   _flatModeForDisk and _flatModeForArc (zpf_flat_view_*): every archive
   level is shown with flat_archive (opened from the disk, nested, by a path,
   or returned to from a nested level), every folder on disk with flat;
   Volumes is never shown flat. A
   level whose archive changed since (from another panel) opens again from
   its source. A zpfm:place: route an earlier build saved is refused
   (ZPFM_ERR_NOT_SUPPORTED). */
#define ZPF_ROUTE_GO_PATH INT64_C(0)
#define ZPF_ROUTE_GO_CHILD INT64_C(1)
#define ZPF_ROUTE_GO_PARENT INT64_C(2)
#define ZPF_ROUTE_GO_REFRESH INT64_C(3)
typedef struct ZpfRouteRequest {
  int64_t struct_size;
  int64_t kind;
  const char *text;
  const char *format;
  int64_t reach;
  int64_t folder;
  int64_t flat;
  int64_t flat_archive;
} ZpfRouteRequest;
/* 1 when an open of the request may read an archive (it may then ask for a
   password and take a while: a panel runs it on a worker with a progress
   window): inside an archive, or a target on disk that is no folder. 0 for
   Volumes and folders on disk. */
int64_t zpf_route_reads_archive(const ZpfRoute *, const ZpfRouteRequest *);
/* How many of the route's innermost levels a request leaves. The panel asks
   about each, innermost first, before it opens (upstream's CloseOneLevel and
   OpenParentArchiveFolder: "File '{0}' was modified. Do you want to update it
   in the archive?"), then calls zpf_route_leave. Volumes leave every level,
   and so does text that is no absolute path (relative, empty) opened as the
   nearest folder (ZPF_NAVIGATION_NEAREST), which shows Volumes; with any
   other reach the open refuses such text before it opens anything, and it
   leaves none, as a zpfm:place: route does with every reach. */
int64_t zpf_route_leaving(const ZpfRoute *, const ZpfRouteRequest *);
/* Level index (0: the outer archive): *identity, a copy of its identity, for
   the question and the update (free it); name, its path from the folder it
   was opened in, as shown (upstream's RelPath; empty for the outer one).
   Same return as zpf_route_text. */
int64_t zpf_route_level(const ZpfRoute *, int64_t index, ZpfOperationIdentity **identity, char *name,
                        int64_t capacity);
/* The panel leaves level index, once asked: discard, the user declined to
   update its changed copy; updated, the level above was written, so the
   levels kept open again from their sources. The hold ends when the panel
   adopts a route without the level (or frees the route): after an open that
   failed, the panel still shows the level, held. */
int64_t zpf_route_leave(ZpfRoute *, int64_t index, int64_t discard, int64_t updated);
/* Opens a request from current (unchanged; NULL is a route showing nothing),
   on the calling thread with callbacks, asking for passwords as
   zpf_password_run. *folder belongs to ctx; *reached is the route it
   shows, for zpf_route_adopt. prompts (may be NULL) receives the questions
   asked. Nothing is returned on failure. A CHILD that is a damaged archive
   fails with its error (ZPFM_ERR_HEADERS, UNEXPECTED_END or
   UNSUPPORTED_METHOD), its type in the context's message; NO_FORMAT is a file
   that is not an archive. */
int64_t zpf_route_open(const ZpfRoute *current, ZpfmCtx *, const ZpfRouteRequest *,
                       const ZpfmReadCallbacks *, ZpfmFolder **folder, ZpfRoute **reached, int64_t *prompts);
/* The panel shows reached now: it holds reached's nested levels, ends the
   holds of current's levels reached does not show, and current becomes
   reached, which is freed (not on a failure). ZPFM_ERR_CHANGED, with nothing
   changed, when current holds a nested level reached does not show whose
   copy is changed and was not left declined (zpf_route_leave with discard;
   one left updated is unchanged): the panel has not asked about it, and its
   copy would go undecided. */
int64_t zpf_route_adopt(ZpfRoute *current, ZpfRoute *reached);
/* Folders History, as upstream's LoadFullPathAndShow keeps it: what the
   panel holding route did (route keeps it across zpf_route_adopt; a copy
   starts afresh). LISTED: it shows route's folder now, kept unless the panel
   is hidden; TIMER: Auto Refresh listed it again, never kept (RefreshListCtrl
   with CalledFromTimer); HIDDEN: the panel is hidden (2 Panels, or hidden
   at start, before its first listing); SHOWN: it is shown again, and the
   folder of a route hidden from the start is kept the first time, as
   upstream lists a panel when 2 Panels first creates it. The history is
   kept in memory and saved at Exit (zpf_places_history_save). Returns
   ZPFM_OK, or why the history could not be kept (zpf_places_save: a store
   whose history cannot be read), which the panel says. */
#define ZPF_ROUTE_VISIT_LISTED INT64_C(0)
#define ZPF_ROUTE_VISIT_TIMER INT64_C(1)
#define ZPF_ROUTE_VISIT_HIDDEN INT64_C(2)
#define ZPF_ROUTE_VISIT_SHOWN INT64_C(3)
int64_t zpf_route_visit(ZpfRoute *route, ZpfmCtx *ctx, int64_t event);
/* Auto Refresh, as 7zFM watches the folder a panel shows (FSFolder.cpp,
   FindFirstChangeNotification): what to watch for the folder the route shows
   or, with request (not NULL), the folder that request will show, worked out
   without opening anything, so that a panel arms the watch before it lists,
   as upstream's CFSFolder::Init does before LoadItems, and misses nothing
   that changes meanwhile. part:
   PATH: the path on disk: the folder, or for an archive's view the archive
   file on disk that holds it; for a location that has gone, the nearest
   folder above it that exists.
   ENTRY: the one entry of PATH that counts when PATH stands for a location
   that has gone (the next part of its path), else "".
   PARENT: the folder above PATH, watched for PATH's own name ("" at "/"):
   7zFM does not watch it; it sees the location renamed, removed or replaced.
   ZPFM_ERR_NOT_SUPPORTED for Volumes, which upstream does not watch. Same
   return as zpf_route_text. Each toolkit watches with its own system's means;
   a refresh waits at least ZPF_REFRESH_WAIT_MS after a change, and at least
   as long as the last refresh took. */
#define ZPF_REFRESH_WATCH_PATH INT64_C(0)
#define ZPF_REFRESH_WATCH_ENTRY INT64_C(1)
#define ZPF_REFRESH_WATCH_PARENT INT64_C(2)
#define ZPF_REFRESH_WAIT_MS INT64_C(180)
/* A listing's window shows once the listing has taken this long, as
   upstream's progress window in wait mode is made only after half a second
   (ProgressDialog2.cpp, kCreateDelay): opening an archive (its Cancel asks
   first, as upstream's), and the windows 7zpfm adds, each with Cancel alone:
   a Flat View listing on disk, Tree view's changes and View's folder totals
   (DIVERGENCES.md). */
#define ZPF_WAIT_WINDOW_MS INT64_C(500)
int64_t zpf_route_watch(const ZpfRoute *, const ZpfRouteRequest *request, int64_t part, char *out,
                        int64_t capacity);
/* The Auto Refresh setting (FM/AutoRefresh) through get (zpfm_settings_get,
   or a frontend's link to it): *on is 1 unless it is set off; a setting that
   cannot be read leaves Auto Refresh off (*on 0) and returns its reason, for
   the panel's warning. While the core's settings store as a whole cannot be
   read, which the startup warning says (zpf_settings_store_warning_text), it
   is the default (*on 1) and ZPFM_OK, unless the reason is NO_MEM or
   TOO_MANY_FILES. */
int64_t zpf_refresh_setting(ZpfExtractSettingsGet get, int64_t *on);
/* Auto Refresh turned on (on 1) or off (0), as upstream's menu item:
   FM/AutoRefresh saved with set (zpfm_settings_set, or a frontend's link to
   it) as a bool, for zpf_refresh_setting. Every panel takes the choice
   until 7zpfm closes, saved or not, and is listed at once when it is turned
   on; one that cannot be saved is said (ZPF_SETTINGS_FAILED_DISPLAY,
   options/zpfm_options.h). Returns set's result, or INVALID_ARG. */
int64_t zpf_refresh_setting_save(ZpfExtractSettingsSet set, int64_t on);
#ifdef __cplusplus
}
#endif
#endif
