/* panel.h — one GTK panel: its Up button and path box, its list in one of
 * upstream's four list modes, its status line and its free space.
 *
 * The list's model is the panel's own GListModel, which is also its
 * GtkSelectionModel: its rows are zpf_display_rows' with ".." as row 0 while
 * shown (zpf_display_parent), each the item zpfm_folder_get_order gives. Its
 * selection is the core's, projected: it answers "is selected" from the
 * core's marks and refuses every change GTK's own list code asks for, so a
 * click, Ctrl+A or a band that reaches GTK's list changes no mark. Clicks,
 * keys and the panel's own band go to the core (zpf_display_press,
 * zpf_display_key, zpf_display_band); Enter opens as the core's open plan
 * says (zpf_open_plan). Qt's ZpfFolderModel and ZpfFolderView are the
 * counterpart.
 *
 * Details is a GtkColumnView with the view's columns (zpf_view_columns), a
 * header click sorting through the core (zpf_view_sort) and every header's
 * menu the column chooser (zpf_view_toggle); a column resized or moved is
 * kept by the view (zpf_view_arrange). Large Icons, Small Icons and List are
 * a GtkGridView on the same model, List turned sideways, the rows per line
 * or column pinned to the count the panel gives the core. Each cell's look
 * is CSS classes: "zpf-marked", "zpf-focused" and "zpf-deleted". The panels'
 * preferences apply as Qt's ZpfFolderView applies them: Show grid lines is
 * Details' row and column separators, Full row select off shows the
 * system's selection on Details' Name cell alone ("zpf-name"), and the Name
 * cell's icon is the item's type with Show real file icons on.
 *
 * The path box is upstream's editable combo box as GTK 4 can have one (G-01):
 * an entry and a menu button, linked, its list in the button's popover,
 * worked out by the core each time it drops down (zpf_route_address_list),
 * one indent deeper each folder along the path. Enter opens what is typed as
 * upstream binds a panel to a path, Escape puts the address back and returns
 * to the list, Tab returns to the list (W-20), as Qt's ZpfPanel::eventFilter;
 * every other key is the entry's unless the window's table marks it for the
 * path box (menu_bar.cpp). The status line is a box of labels (G-02); the
 * free space of the path the core names (zpf_space_path) is read off the
 * window's thread (the Linux layer's ZpfSpaceReads and zpfReadSpace), as
 * Qt's ZpfSpaceReader.
 *
 * Auto Refresh, Flat View and Tree view are Qt's ZpfFolderModel's
 * (folder_refresh.cpp, folder_modes.cpp). Auto Refresh watches what the core
 * names (zpf_route_watch, zpf_watch_subfolders) with the Linux layer's
 * inotify watch (folder_watch.h), its descriptor a g_unix_fd_add source; a
 * change lists the folder again ZPF_REFRESH_WAIT_MS later, and at least as
 * long after as the last refresh took (W-41), never while a modal window is
 * open. Flat View's setting is the core's (zpf_flat_view); a listing on disk
 * that takes ZPF_WAIT_WINDOW_MS shows a window with Cancel alone, as do Tree
 * view's changes and its listings. Tree view's rows are the core's
 * (zpf_tree_list), the Name cell indented by the row's depth after the
 * indicator of a folder that expands ("treeIndicator"), whose click expands
 * or collapses it, with Alt everything below it.
 *
 * An open that may read an archive runs on a worker with an engine context
 * of its own (Qt's openArchive), its "Opening archive" window shown once it
 * takes ZPF_WAIT_WINDOW_MS, its passwords asked on the window's thread; the
 * panel takes that context with the folder it shows. Each folder's
 * operation identity is captured as it is shown.
 *
 * Lifetime: the context given is borrowed; its owner closes it after the
 * panel. The contexts of archives opened since are the panel's. */
#ifndef ZPF_GTK_PANEL_H
#define ZPF_GTK_PANEL_H

#include <gtk/gtk.h>

#include "engine_link.h"
#include "folder_watch.h"
#include "space_reader.h"
#include "../../abi/archive/zpfm_operation_identity.h"
#include "../../abi/display/zpfm_display.h"
#include "../../abi/display/zpfm_view.h"
#include "../../abi/metadata/zpfm_metadata.h"
#include "../../abi/navigation/zpfm_navigation.h"
#include "../../abi/options/zpfm_options.h"
#include "../../abi/tree/zpfm_tree.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

// A list's presses of the left button, each told from the one before by the
// events' own times and places, where a GtkGestureClick's count cannot tell
// a double click: a cell's gesture counts its own widget's presses, which
// start afresh once the rows are made again, and a claim of the press by
// another gesture ends a count. The events' times, not the handlers': a
// press handled late (after a slow listing) is still its double click's
// second.
class ZpfGtkClicks {
public:
  // Whether the press gesture is handling, at x, y in coordinates that
  // outlast the rows (the list's), is a double click's second: within GTK's
  // double-click time and distance of the press before it, itself no second
  // (a third press starts afresh, as Qt's).
  bool secondPress(GtkGestureClick *gesture, double x, double y);
  // The press before is forgotten: the next is a first.
  void forget() { known_ = false; }

private:
  bool known_ = false;
  guint32 time_ = 0;
  double x_ = 0, y_ = 0;
};

class ZpfGtkPanel {
public:
  ZpfGtkPanel(const ZpfEngineLink *link, ZpfmCtx *ctx);
  ~ZpfGtkPanel();
  ZpfGtkPanel(const ZpfGtkPanel &) = delete;
  ZpfGtkPanel &operator=(const ZpfGtkPanel &) = delete;

  // The panel's widget: its Up button ("panelUp") and path box over its list,
  // its status line ("panelStatus") and its free space ("diskSpace").
  GtkWidget *widget() const { return box_; }
  // The path box: its entry ("panelAddress"), the button that drops its list
  // down ("panelAddressList") and the list ("panelAddressRows"), whose rows
  // are the entries below.
  GtkEntry *addressEntry() const { return GTK_ENTRY(address_); }
  GtkMenuButton *addressButton() const { return GTK_MENU_BUTTON(addressButton_); }
  GtkListView *addressRows() const { return GTK_LIST_VIEW(addressRows_); }
  GtkWidget *upButton() const { return up_; }
  struct AddressEntry {
    int64_t kind, indent;
    std::string label, path;
  };
  const std::vector<AddressEntry> &addressEntries() const { return addresses_; }
  // The path box takes the focus, its text selected, and with drop its list
  // drops down (upstream's SetFocusToPath: Alt+F1, Alt+F2).
  void focusAddress(bool drop);
  // A path typed or picked, opened as upstream's BindToPathAndRefresh
  // (ZPF_NAVIGATION_NEAREST): the list takes the focus once it opens; the box
  // shows the folder shown either way; why it did not open is said in a box.
  void openAddress(const std::string &path);
  // The list as it drops down: the folders along the path, each one indent
  // deeper, then Documents, Volumes and each volume; what could not be listed
  // is said in the status line.
  void fillAddressList();
  // Details' list ("panelList"), the other modes' ("panelGrid"), and their
  // model, which is their selection model.
  GtkColumnView *view() const { return view_; }
  GtkGridView *grid() const { return grid_; }
  GListModel *rows() const;
  // The list shown now: Details' or the grid.
  GtkWidget *list() const;
  // The list's key controller (capture phase, on both lists): Enter opens,
  // the list keys go to the core, and it claims every other key, so the
  // list's own bindings never act.
  GtkEventController *keys() const { return keys_; }
  // The list's wheel (capture phase): in List the plain wheel scrolls
  // sideways, as upstream's list.
  GtkEventController *wheel() const { return wheel_; }

  // A path the user gave, opened as upstream binds a panel to it (reach:
  // ZPF_NAVIGATION_*). False, with the reason, when it does not open: the
  // panel shows what it showed. *result is the open's result and *prompts
  // the passwords asked, for the start's message (zpf_navigation_failure).
  // *openErrors: the archive's open errors after a failure
  // (zpf_open_errors_text), empty for none; errors that cannot be read for
  // memory refuse the open as out of memory, another failure is said in
  // their place. An archive opened says its open errors in a box.
  bool openPath(const std::string &path, int64_t reach, std::string *error, int64_t *result = nullptr,
                int64_t *prompts = nullptr, std::string *openErrors = nullptr);
  // The other panel, peer, opens its focused folder here (Alt+Left and
  // Alt+Right, upstream's OnSetSubFolder): from a copy of its route, so its
  // archive levels stay open; nothing happens with no folder focused. False,
  // with what to say (empty for nothing), when it does not open.
  bool openSubFolderOf(const ZpfGtkPanel &peer, std::string *error);
  // The panel's own Open, as Enter and a double click run it without a
  // window (the window's is launch.cpp's zpfLaunchSelection): ".." focused
  // goes up where the core's plan says (ZPF_OPEN_STEP_UP); else the operated
  // items are opened as it plans them: a folder entered, a file opened as an
  // archive in the panel. False, with what to say and, given title, its
  // box's title, when that fails.
  bool open(std::string *error, std::string *title = nullptr);
  // Item name of the folder shown entered (a folder), or opened as an
  // archive (format: "" any, "*", "#" or a type), as Open's NAVIGATE step
  // takes it (ZPF_ROUTE_GO_CHILD). False, with what to say (empty for a
  // cancel) and *result the open's result, when it does not open; then
  // navigationFailed() is the path that did not open and navigationDetail()
  // the engine's detail, for zpf_open_failure_text (both empty when the
  // panel refused before the open).
  bool enter(const std::string &name, bool folder, const std::string &format, std::string *error,
             int64_t *result);
  const std::string &navigationFailed() const { return navigationFailed_; }
  const std::string &navigationDetail() const { return navigationDetail_; }
  // View (F3) on disk with folders among the operated items, as upstream's
  // EditItem (zpf_metadata_scan_operated): their totals counted, Qt's
  // countOperatedFolders, in a window with Cancel once it takes
  // ZPF_WAIT_WINDOW_MS. Whether View is done (it counted any, or the count
  // failed); *error the first folder that could not be counted, by name,
  // with its reason (empty for none and for a cancel).
  bool countOperatedFolders(std::string *error);
  // The 7-Zip submenu's Open archive (format "") and its parsers' entries
  // (format "*", "#", "#:e" or a type): the one operated item opened in the
  // panel as an archive of that type, as upstream's context menu opens its
  // item (ContextMenu.cpp, kOpen) and Open Inside plans it
  // (ZPFM_OPEN_INSIDE). False, with what to say (empty for nothing: Open
  // archive's cancel, or a file that is no archive), when it does not open.
  bool openAsArchive(const std::string &format, std::string *error);
  // Up: the folder above, the folder left focused and selected.
  bool up(std::string *error);
  // A left press on a display row (-1: blank space), with ZPF_KEY_SHIFT and
  // ZPF_KEY_CTRL; the core's result.
  int64_t press(int64_t row, int64_t modifiers, bool right = false);
  // A press of the left button as the cells' (with their padding) and the
  // blank space's gestures give it: the display row (-1: blank space),
  // whether on its Name cell (a grid's cell is the item's), the press count
  // and the modifiers. With Full row select off only the Name cell counts as
  // the row; a double click on a row opens, as upstream's list (OnDoubleClick:
  // Open); the first press goes to the core. With Single click on, a double
  // click's second press does nothing, as Qt's: its first release opened the
  // item.
  void pressAt(int64_t row, bool nameCell, int presses, int64_t modifiers);
  // The press's release, as a cell's gesture gives it: on the row pressed,
  // the pointer moved less than 4 pixels (-1: elsewhere). With Single click
  // on, a press without modifiers on a row opens it here, as upstream's
  // one-click activation (LVS_EX_ONECLICKACTIVATE) and Qt's
  // ZpfFolderView::mouseReleaseEvent.
  void releaseAt(int64_t row);
  // A drag of the left button on the list, as the cells' and the blank
  // space's drag gestures give it (each grouped with its click, which gives
  // the press to pressAt first): its press at x, y in the list's coordinates
  // (list()), the pointer moved by dx, dy from there, then its end (the
  // release, or GTK's cancel). A press on blank space (with Full row select
  // off, a cell outside Name) arms the band, upstream's list view marquee as
  // Qt's ZpfFolderView draws it: past GTK's drag threshold it begins, a
  // rectangle shows over the rows ("panelBand", below Details' header), and
  // each move gives the core every display row it covers, whether GTK has
  // made the row's cells or not (zpf_display_band; in Details those whose
  // Name cell it touches, with Full row select on those across its height).
  // With the pointer past the rows' edge the list scrolls, the band growing.
  // None in alternative selection mode. A listing ends it, its rows staying
  // selected, and the rest of the drag does nothing.
  void dragBegin(double x, double y);
  void dragTo(double dx, double dy);
  void dragEnd();
  // Whether a band is being dragged.
  bool banding() const { return banding_; }
  // A list key (ZPF_KEY_*), with modifiers; the core's result, NOT_SUPPORTED
  // for a key that is not a list key.
  int64_t key(int64_t key, int64_t modifiers);
  // Whether the right-hand Ctrl is held, as the list's key controller saw
  // it pressed and neither its release nor a key without Ctrl since (GDK's
  // state does not say which Ctrl).
  bool rightControl() const { return rightControl_; }
  // The press of the right button's release on the list at x, y (the
  // scrolled window's), with Shift held or not: the context menu, as
  // upstream's list opens it (contextMenu, set by the window).
  void contextAt(double x, double y, bool shift);
  // The display row under x, y in the list's coordinates (list()), as the
  // band takes a row (bandRows), -1 for none: a drop's folder row.
  int64_t rowAt(double x, double y) const;
  // Drags (file_clipboard.cpp's zpfDragContent), as Qt's startDrag: a
  // GtkDragSource on each item's Name cell (a grid's cell) grouped with its
  // click, from an item's name but "..", and one for the right button on
  // the list grouped with its click, from a row of a folder on disk, whose
  // release then opens no context menu. A plain press on a selected item's
  // name is given to the core at its release, as Qt's deferred press, so
  // that a drag takes the whole selection; a drag that starts drops it.

  // Set by the window (menu_bar.cpp): Enter, a double click and a single
  // click's open run openRow instead of open, as the menu's Open runs it;
  // changed runs after each change of folder, marks, focus, mode or sort;
  // contextMenu opens the context menu at x, y (keyboard: the focused row).
  std::function<void()> openRow;
  // A click on the focused name of a list that had the focus, no double click.
  std::function<void()> nameClicked;
  std::function<void()> changed;
  std::function<void(double x, double y, bool keyboard, bool shift)> contextMenu;
  // Set by the window: the right-hand Ctrl with a top-row digit pressed on
  // the list, Shift held or not (W-22: a bookmark opened, or kept with Shift);
  // a history visit that could not be saved, in the core's words.
  std::function<void(int digit, bool shift)> bookmarkKey;
  std::function<void(const std::string &)> historyFailed;
  // The panels' preferences read again (the Time menu's choice), the cells
  // and the status line drawn again, the lasting warnings said again.
  void loadOptions();
  // The metadata id the folder is sorted by (ZPF_META_NoProperty: unsorted),
  // -1 while the panel shows nothing.
  int64_t sortId() const;
  // Whether the folder shown has a folder above it.
  bool hasParent() const { return folder_ && !routeText(ZPF_ROUTE_PARENT).empty(); }
  // The display row the core focuses, -1 for none; a focus that cannot be
  // read is none, with the read's failure in *result, and what asked stops
  // there.
  int64_t focusRow(int64_t *result = nullptr) const;

  // The list mode (ZPF_LIST_MODE_*, zpfm_view.h).
  int64_t listMode() const { return mode_; }
  // Shows the list in mode, as upstream's SetListViewMode: the rows, marks
  // and focus stay, the list scrolled to its start and then to the focus.
  // Into Tree view or out of it the folder is listed again, as Qt's
  // setTreeView; one that cannot be listed so keeps the mode, said in a box,
  // and false. Before the panel shows a folder only the mode changes.
  bool setListMode(int64_t mode);

  // Auto Refresh: whether it is on, as FM/AutoRefresh was read
  // (zpf_refresh_setting; one that cannot be read is said at every listing).
  // The menu's choice applied to this panel: watched again, or nothing
  // watched, and listed at once when turned on; the window saves it.
  bool autoRefresh() const { return autoRefresh_; }
  void setAutoRefresh(bool on);
  // Refresh, as upstream's RefreshListCtrl_SaveFocused: the folder opened
  // again from its sources, its marks and focus kept (a folder on disk that
  // can no longer be listed shows empty, its reason in the status line). One
  // that fails keeps its rows, said stale in the status line: false, with
  // why. A Flat View listing cancelled is no failure. After a change made
  // here, focus (an item's NAME) is focused and selected instead, marked
  // unless in upstream's alternative selection mode, and created (Create
  // Folder, Create File) drops the marks outside that mode
  // (zpf_display_change), as Qt's.
  bool refresh(std::string *error, const std::string &focus = {}, bool created = false);
  // Beside the count: the subfolders past the watch's limit (W-43).
  const std::string &refreshNotice() const { return refreshNotice_; }
  // The watch, whose registration tests replace (addWatch).
  ZpfFolderWatch &refreshWatch() { return *watch_; }
  // Whether an Auto Refresh listing is due (its timer runs), for the
  // scenario adapter, as Qt's ZpfFolderModel::refreshDue.
  bool refreshPending() const { return refreshSource_ != 0; }
  // Flat View: whether the folder shown is flat; the setting where the panel
  // is (zpf_flat_view: an archive's in an archive, else the disk's); turned
  // on or off as upstream's ChangeFlatMode, the folder listed again (in
  // Volumes only the setting changes), false with why when it does not list,
  // the panel as it was (a Cancel says nothing). The archive setting is the
  // one kept between starts (zpf_flat_view_load, zpf_flat_view_save).
  bool flatView() const { return flat_; }
  bool flatSetting() const;
  bool setFlatView(bool on, std::string *error);
  bool flatArchive() const { return flatSettings_.archive != 0; }
  void setFlatArchive(bool on) { flatSettings_.archive = on ? 1 : 0; }
  // Tree view: whether the folder is listed as a tree; a display row's item
  // there (zpf_tree_item; flags 0 for ".." and outside Tree view).
  bool treeShown() const { return treeShown_; }
  ZpfTreeItem treeRow(guint row) const;
  // A folder's row expanded or collapsed (zpf_tree_expand, zpf_tree_collapse),
  // with all everything below it, as Qt's changeTree: a change that lists
  // folders shows its window once it takes ZPF_WAIT_WINDOW_MS, and a folder
  // that cannot be listed is said in a box. Whether it changed.
  bool treeChange(int64_t row, bool expand, bool all);
  // A left press on a row's indicator, as its cell's gesture gives it: the
  // folder expanded or collapsed, with ZPF_KEY_ALT everything below it. A
  // double click's second press never comes here: it changes nothing more,
  // as Qt's mouseDoubleClickEvent.
  void indicatorPressed(int64_t row, int64_t modifiers);
  // The indicator of a bound Details row, NULL when that row is not bound.
  GtkWidget *indicator(guint row) const;
  // An item's NAME (in Flat View and Tree view its path below the folder),
  // whether it is a folder, and, in an archive, the name its copy is written
  // under (zpf_archive_name, ZPF_ARCHIVE_NAME_WRITTEN; a name on disk as it
  // is). A name that cannot be read or made is the result, out of memory for
  // one that cannot be held too (a name is as long as its archive says), and
  // *name or *written is empty: what asked stops there, with that reason.
  int64_t itemName(int64_t item, std::string *name) const;
  // The item's IS_FOLDER, false when the engine gives none; false with the
  // read's failure in *result when it cannot be read, and what asked stops
  // there (as Qt's).
  bool itemIsFolder(int64_t item, int64_t *result) const;
  int64_t writtenName(const std::string &name, std::string *written) const;
  // The grid's rows per line (List: per column) and the rows a page moves,
  // as the panel gives them to the core (ZpfListGeometry); 1 and 0 in
  // Details.
  int64_t stride() const { return stride_; }
  int64_t page() const;
  // A grid cell's size, as Qt's modeCellSize: Large Icons 10 average
  // characters by an icon over two lines, at least 75 by 75; the others the
  // widest name and 24, at least 128, by a line and 2, at least 17.
  int cellWidth() const { return cellWidth_; }
  int cellHeight() const { return cellHeight_; }

  // A sort as a header click and the View menu's Sort By ask it (upstream's
  // SortItemsWithPropID): zpf_view_sort with ZPFM_SORT_DEFAULT, the rows
  // then in the core's order with the focus in view, the header showing the
  // core's sort. A sort the core refuses is said in the status line, in the
  // core's words. The core's result.
  int64_t sortBy(int64_t id);
  // The column chooser, every header's menu (upstream's
  // ShowColumnsContextMenu): the folder's columns in its order, each
  // checked while shown, Name disabled, each an action "toggle-<id>" of the
  // group "columns" on the list.
  GMenuModel *columnMenu() const { return G_MENU_MODEL(columnMenu_); }
  GActionGroup *columnActions() const { return G_ACTION_GROUP(columnActions_); }
  // The chooser's choice: the column shown or hidden by the core
  // (zpf_view_toggle), which saves it; a failure is said in the status line.
  int64_t toggleColumn(int64_t id);
  // A column resized or moved is given to the view (zpf_view_arrange) 0.4 s
  // after the last change, as Swift's; this gives it now. A failure to save
  // is said in the status line.
  void flushArrangement();

  // The display row's text in shown column column, as its cell shows it.
  std::string cellText(guint row, guint column) const;
  // The shown columns' metadata ids and captions, in the order shown.
  std::vector<int64_t> columnIds() const;
  std::vector<std::string> captions() const;
  // A bound cell's widget, which carries the look's classes: the display
  // row's in the column of metadata id (in the grid, Name), NULL while that
  // row is not bound in the list shown.
  GtkWidget *cellWidget(guint row, int64_t id) const;
  // What the panel shows: the route's address (Volumes in the panel's words).
  std::string address() const;
  // The main window's title for the folder (ZPF_ROUTE_TITLE).
  std::string titleText() const { return routeText(ZPF_ROUTE_TITLE); }
  // Runs after each listing, once the path box shows its folder.
  std::function<void()> listed;
  // The route's path (ZPF_ROUTE_PATH), empty while the panel shows nothing.
  std::string path() const { return folder_ ? routeText(ZPF_ROUTE_PATH) : std::string(); }
  // The folder kept at Exit for the next start (ZPF_ROUTE_RESTORE), and the
  // path whose free space the status line shows (zpf_space_path).
  std::string restorePath() const { return folder_ ? routeText(ZPF_ROUTE_RESTORE) : std::string(); }
  std::string spacePath() const;
  // As 7zpfm ends (Exit, the close button), every archive level the panel
  // shows left as the core plans it, the changed ones asked about
  // (zpfLeaveArchiveLevels), as Qt's closeFolder; the panel opens nothing
  // afterwards. Returns ZPFM_OK, or the failure of a leave that could not go
  // on (out of memory): the levels stay held and shown, the window stays
  // open, and stay() lets a panel that had left its own open again.
  int64_t leaveArchives();
  void stay() { navigating_ = false; }
  // The window the panel is in, its boxes' parent (NULL while it is in none).
  GtkWindow *owner() const;
  // Whether the engine keeps places (bookmarks and Folders History); the
  // places it keeps (ZPFM_PLACES_BOOKMARKS, ZPFM_PLACES_HISTORY), the folder
  // shown kept as a bookmark (zpf_places_save: the path shown, as upstream's
  // _currentFolderPrefix), Folders History replaced: the store's result.
  bool placesAvailable() const;
  int64_t places(int64_t kind, std::vector<std::string> *out) const;
  int64_t setBookmark(int slot);
  int64_t replaceHistory(const std::vector<std::string> &paths);
  // The panel hidden or shown again (2 Panels, or hidden at the start), as
  // Folders History keeps it (zpf_route_visit); the last visit's failure to
  // save, empty for none.
  void setShown(bool shown);
  const std::string &historyFailure() const { return historyFailure_; }
  ZpfmFolder *folder() const { return folder_; }
  // The engine context the folder shown was opened on.
  ZpfmCtx *context() const { return ctx_; }
  // The names of what (ZPFM_SEL_*), the items as the core gives them
  // (zpf_display_selection), each by its NAME (itemName); none while no
  // folder shows. A selection or a name that cannot be read is the result,
  // out of memory for a list that cannot be held too, and *names is empty:
  // no command takes the names read so far, or none, for the selection.
  int64_t selectedNames(int64_t what, std::vector<std::string> *names) const;
  // The folder shown's operation identity (zpf_operation_identity_capture),
  // which every operation on an archive is bound to; null on disk.
  using Identity = std::shared_ptr<ZpfOperationIdentity>;
  Identity identity() const { return shown_; }
  // Rename's field over the name of its item in the list, as upstream's list
  // edits it (LVS_EDITLABELS): Enter, Tab or leaving it renames, as does its
  // row scrolled out of view; Escape keeps the name, and so does a name left
  // as it was; a list made again under it ends it. done is called with the name typed once the
  // event that ended the edit is done, a click on another row included.
  void editName(const char *name, std::function<void(const std::string &)> done);
  void endNameEdit(bool rename, bool toList);
  // Whether the panel shows an archive's view (Qt's inspection).
  bool inspection() const;
  // The folder's provider (ZPFM_PROVIDER_*), -1 while it shows none or does
  // not say; in *result, when given, a read's failure, else ZPFM_OK.
  int64_t providerKind(int64_t *result = nullptr) const;
  // The item a display row shows, -1 for "..", or for no row.
  int64_t itemAt(guint row) const;
  bool dots() const { return dots_; }
  // The panels' preferences (zpf_panel_options), read when the panel is made.
  const ZpfPanelOptions &options() const { return options_; }
  // A warning said in the status line in the count's place until the next
  // listing (empty for none), and the status line read again. warning() is
  // the one shown: the lasting warnings, this one, then what Auto Refresh
  // cannot watch, as Qt's refreshWarning; an action's failure over them
  // until the marks change.
  void setWarning(const std::string &warning);
  std::string warning() const;
  // The core's marks changed: GTK draws them again, its focus follows
  // showRow (-1: stays) and the status line says them, an action's failure
  // no more.
  void marksChanged(int64_t showRow);

private:
  struct Cell;
  bool go(const ZpfRouteRequest &request, const std::string &shown, std::string *error,
          const ZpfDisplayState *state, int64_t *result = nullptr, int64_t *prompts = nullptr,
          std::string *openErrors = nullptr, const ZpfRoute *from = nullptr);
  void visited(int64_t result);
  void showAddress();
  void buildHeader();
  static gboolean addressKey(GtkEventControllerKey *, guint keyval, guint, GdkModifierType state,
                             gpointer panel);
  bool show(ZpfmFolder *folder, ZpfRoute *reached, std::string *error, const ZpfDisplayState *state,
            ZpfmCtx *ctx, std::shared_ptr<ZpfmCtx> owned, int64_t *result = nullptr);
  // view's columns (zpf_view_columns), read before anything shown is
  // replaced by them: a read that fails is the result, nothing read. The
  // folder type's columns are few, so memory that runs out there ends 7zpfm
  // at the fatal exit (core/os/fatal_exit.hpp).
  int64_t viewColumns(const ZpfView *view, std::vector<ZpfViewColumn> *columns) const;
  void buildColumns(const std::vector<ZpfViewColumn> &columns);
  void buildColumnMenu(const std::vector<ZpfViewColumn> &columns);
  // An item's NAME for the view (a cell's text, an icon's type), empty when
  // it cannot be read, why in *result, the view then left unlisted
  // (unlistLater), as Qt's.
  std::string shownItemName(int64_t item, int64_t *result = nullptr) const;
  // The view shows no row and the status line says why (Refresh lists the
  // folder again), as treeChanged leaves rows that cannot be read.
  void unlist(int64_t why);
  // A value a cell draws that cannot be read: the view is unlisted once what
  // GTK is binding has returned, as Qt's on the same failures (a NAME or
  // IS_FOLDER that cannot be read, a value out of memory).
  void unlistLater(int64_t why) const;
  void showSort();
  void scheduleArrangement();
  void arrangeColumns();
  void measureCells();
  void pinGrid();
  void scrollTo(guint row, GtkListScrollFlags flags);
  // GTK told that the rows from `from` changed (removed rows gone, added
  // rows new), the keyboard kept in the list if it had it.
  void rowsChanged(guint from, guint removed, guint added);
  static gboolean showLater(GtkWidget *, GdkFrameClock *, gpointer panel);
  void look(const Cell &cell) const;
  void refreshStatus();
  void openNow();
  bool gridMode() const { return mode_ < ZPF_LIST_MODE_DETAILS; }
  bool relist(std::string *error, const std::string &focus = {}, bool created = false);
  void rebuildWatches();
  void armWatches(const ZpfRouteRequest &request);
  void scheduleRefresh();
  void stopRefresh();
  void treeChanged(int64_t first);
  int64_t runTree(const std::string &name, const std::function<int64_t(int64_t (*)(void *), void *)> &run);
  static gboolean refreshDue(gpointer panel);
  static gboolean watchReadable(gint, GIOCondition, gpointer panel);
  std::string routeText(int64_t field) const;
  // The archive's open errors (zpf_open_errors_text): folder's archive's,
  // or with none the context's last open that failed; *result the read's.
  std::string openErrorsText(ZpfmCtx *ctx, ZpfmFolder *folder, int64_t *result) const;
  GIcon *itemIcon(int64_t item) const;
  const char *valueText(guint row, int64_t id) const;
  GtkListItemFactory *factory(bool grid, int64_t id, int64_t kind);
  static void cellSetup(GtkSignalListItemFactory *, GObject *object, gpointer panel);
  static void cellBind(GtkSignalListItemFactory *, GObject *object, gpointer panel);
  static void cellTeardown(GtkSignalListItemFactory *, GObject *object, gpointer panel);
  static void cellPressed(GtkGestureClick *gesture, int presses, double x, double y, gpointer cell);
  static void cellReleased(GtkGestureClick *, int, double x, double y, gpointer cell);
  static void blankPressed(GtkGestureClick *gesture, int presses, double, double, gpointer panel);
  const Cell *paddingCell(double x, double y) const;
  static void paddingPressed(GtkGestureClick *gesture, int, double x, double y, gpointer panel);
  static void paddingReleased(GtkGestureClick *, int, double x, double y, gpointer panel);
  GtkGesture *addDrag(GtkWidget *on, GtkGesture *click);
  static void dragBegun(GtkGestureDrag *gesture, double x, double y, gpointer panel);
  static void dragUpdated(GtkGestureDrag *, double dx, double dy, gpointer panel);
  static void dragEnded(GtkGestureDrag *, double, double, gpointer panel);
  void endBand();
  graphene_point_t inContent(double x, double y) const;
  graphene_rect_t rowsArea() const;
  std::vector<int64_t> bandRows(const graphene_rect_t &band) const;
  static gboolean bandScrolled(gpointer panel);
  void scrollBand();
  static gboolean keyPressed(GtkEventControllerKey *, guint keyval, guint keycode, GdkModifierType state,
                             gpointer panel);
  static void keyReleased(GtkEventControllerKey *, guint keyval, guint, GdkModifierType, gpointer panel);
  static GdkContentProvider *cellDragPrepared(GtkDragSource *source, double x, double y, gpointer cell);
  static GdkContentProvider *secondaryDragPrepared(GtkDragSource *source, double x, double y, gpointer panel);
  static void dragStarted(GtkDragSource *, GdkDrag *drag, gpointer panel);
  GdkContentProvider *dragFrom(GtkDragSource *source, bool right);
  static void secondaryPressed(GtkGestureClick *gesture, int, double x, double y, gpointer panel);
  static void secondaryReleased(GtkGestureClick *gesture, int, double x, double y, gpointer panel);
  static gboolean wheelScrolled(GtkEventControllerScroll *, double dx, double dy, gpointer panel);
  static void sortChanged(GtkSorter *, GtkSorterChange, gpointer panel);
  static void columnResized(GObject *, GParamSpec *, gpointer panel);
  static void columnsMoved(GListModel *, guint, guint, guint, gpointer panel);
  static void viewportChanged(GtkAdjustment *, gpointer panel);
  // GTK's column view does not mirror its scrolling across right to left,
  // as its lists do (GTK 4.14: its value is from the left, its start, where
  // Name is, at the right). Right to left in Details and Tree view the panel
  // keeps the view where it was from that start, as a list keeps it: at the
  // start as it opens, and there as it grows or shrinks. fromStart_ is how
  // far from it the view is scrolled.
  bool columnsMirrored() const;
  double acrossTarget(GtkAdjustment *across) const;
  static void acrossChanged(GtkAdjustment *across, gpointer panel);
  static gboolean acrossKept(GtkWidget *, GdkFrameClock *, gpointer panel);
  static void acrossScrolled(GtkAdjustment *across, gpointer panel);
  static void columnChosen(GSimpleAction *action, GVariant *, gpointer panel);

  const ZpfEngineLink *link_;
  ZpfmCtx *ctx_;
  // The context of an archive opened on a worker, once the panel shows its
  // folder (ctx_ then), and the folder's identity.
  std::shared_ptr<ZpfmCtx> owned_;
  Identity shown_;
  ZpfRoute *route_ = nullptr;
  ZpfView *zview_ = nullptr;
  ZpfmFolder *folder_ = nullptr;
  ZpfMetadata *metadata_ = nullptr;
  ZpfPanelOptions options_{};
  ZpfExtractSettingsGet get_ = nullptr;
  bool dots_ = false;
  std::string warning_;
  // Rows that could not be read or shown (unlist, Tree view's rows read
  // again): said until they are read again or the folder is listed, as Qt's.
  std::string displayWarning_;
  // An action's failure (a focus move, a sort, the columns), said over the
  // listing's warning until the marks change, as Qt's statusFailed.
  std::string actionWarning_;
  void actionFailed(const std::string &said);
  // The warnings every listing says again, as Qt's lastingWarning: a
  // preference that could not be read (until the options are read again),
  // then Auto Refresh's setting that could not be read or a display that
  // could not be saved (until Auto Refresh's choice).
  std::string optionsWarning_, settingsWarning_;
  std::string lastingWarning() const;
  std::string historyFailure_;
  // The last open that failed: its path and the engine's detail (enter).
  std::string navigationFailed_, navigationDetail_;
  // The address the box showed at the last listing, and the path whose free
  // space was asked for last, the one whose line shows.
  std::string shownAddress_, spaceAsked_;
  std::vector<AddressEntry> addresses_;
  int64_t mode_ = ZPF_LIST_MODE_DETAILS;
  int64_t stride_ = 1;
  double fromStart_ = 0;
  guint acrossTick_ = 0;
  // The row a scroll left for once the list has its size (-1: none), and
  // the frame's callback that scrolls to it (scrollTo).
  int64_t showLater_ = -1;
  guint showTick_ = 0;
  int cellWidth_ = 128, cellHeight_ = 17;
  // The row a press without modifiers was on, for its release (-1: none);
  // with Single click on, presses are ignored until quiet_ (monotonic time)
  // after an item opened on one.
  int64_t pressed_ = -1;
  gint64 quiet_ = 0;
  // A plain press on a selected item's name, given to the core at its
  // release (-1: none).
  int64_t deferred_ = -1;
  // The band: armed by a press on blank space, with that press's modifiers;
  // being dragged; the drag's press in the list's coordinates, and in its
  // content (inContent), where the band keeps its origin as the list
  // scrolls; the pointer's last offset from the press; its rectangle; its
  // scrolling's timer, and whether its last tick scrolled.
  bool bandArmed_ = false, banding_ = false, bandStepped_ = false;
  int64_t bandModifiers_ = 0;
  graphene_point_t dragFrom_{}, bandOrigin_{}, dragAt_{};
  GtkWidget *band_ = nullptr;
  guint bandScroll_ = 0;
  bool rightControl_ = false;
  // The right button is down on the list: its release opens the menu.
  bool menuPending_ = false;
  // While the panel lays out its columns or shows the core's sort, GTK's
  // notices of it are not the user's.
  bool projecting_ = false;
  guint arrangeSource_ = 0;
  // A view to unlist once GTK's binding has returned, and why.
  mutable guint unlistSource_ = 0;
  mutable int64_t unlistWhy_ = 0;
  // The cells' value read, and a cell's text made from it, reused for every
  // cell (valueText).
  mutable std::string cellRead_, cellShown_;
  std::vector<Cell *> cells_;
  // The name edited in the list, and the click on a name that may start it.
  bool placeName();
  void dropNameClick();
  GtkWidget *nameEdit_ = nullptr;
  std::string nameShown_;
  std::function<void(const std::string &)> nameDone_;
  int64_t nameRow_ = -1;
  int nameTicks_ = 0;
  gint64 focusedAt_ = 0;
  bool nameHit_ = false, nameClick_ = false;
  guint nameTimer_ = 0;
  GObject *model_ = nullptr;
  GtkWidget *box_ = nullptr;
  GtkColumnView *view_ = nullptr;
  GtkGridView *grid_ = nullptr;
  GtkWidget *scroll_ = nullptr;
  GtkEventController *keys_ = nullptr;
  GtkEventController *wheel_ = nullptr;
  GMenu *columnMenu_ = nullptr;
  GSimpleActionGroup *columnActions_ = nullptr;
  GtkWidget *status_[4] = {};
  GtkWidget *archiveStatus_ = nullptr;
  // The last press on a cell's padding, for its release; the presses there,
  // and the last on a Tree view indicator, for a double click's second.
  double paddingX_ = 0, paddingY_ = 0;
  ZpfGtkClicks paddingClicks_, indicatorClicks_;
  GtkWidget *up_ = nullptr, *address_ = nullptr, *addressButton_ = nullptr, *addressRows_ = nullptr;
  GtkWidget *space_ = nullptr;
  GtkStringList *addressList_ = nullptr;
  // The free-space reads, ended first as the panel goes.
  std::unique_ptr<ZpfSpaceReads> spaceReads_;
  // Auto Refresh: the watch and its source, the pending refresh and its
  // wait, the watches set before a listing (armWatches), when the listing
  // whose watches rebuildWatches sets next began (0 once they are set), and
  // what cannot be watched, as rebuildWatches last said it, or that reading
  // the watch failed.
  std::unique_ptr<ZpfFolderWatch> watch_;
  guint watchSource_ = 0, refreshSource_ = 0;
  int64_t refreshWait_ = ZPF_REFRESH_WAIT_MS;
  bool autoRefresh_ = true, preArmed_ = false;
  // Listing again (Refresh, Flat View, Tree view), opening a folder, or
  // Auto Refresh's own listing, which is not a visit in Folders History.
  bool refreshing_ = false, navigating_ = false, timerRefresh_ = false;
  gint64 listedAt_ = 0;
  std::string refreshNotice_, watchWarning_;
  ZpfFlatView flatSettings_{0, 0};
  bool flat_ = false;
  ZpfTree *tree_ = nullptr;
  bool treeShown_ = false;
};

#endif
