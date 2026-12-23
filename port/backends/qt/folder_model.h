/* folder_model.h — QAbstractTableModel over ABI rows, columns and order.
 *
 * One open folder, projected through the flat-C seam. Three rules carry the whole design:
 *
 *   1. ROWS ARE POSITIONS, NOT ITEMS. A model row is a display position; the provider item
 *      it shows comes from the engine's materialised order vector
 *      (zpfm_folder_get_order). Item indices never leak into row numbers: read them with
 *      ItemIndexRole. The vector is the model's only ordering state.
 *   2. ORDERING IS THE ENGINE'S JOB. This class owns no comparator, no collator, no sort
 *      helper of any kind (model_test proves it behaviourally against an engine whose
 *      order vector no comparison could produce). sort() is a request to
 *      zpfm_folder_resort() plus a re-read, nothing else.
 *   3. NOTHING IS CACHED THAT THE SEAM CAN RE-READ. Item values cross once per data() call
 *      and are copied before returning: zpfm.h says a prop's payload is context scratch,
 *      valid only until the next call on that context. Folder state (provider, read-only,
 *      sort triple) is read from folder props 103/104/105/106/107 on demand, never mirrored.
 *
 * Lifetime: the context is borrowed — its owner must close it only after this model is
 * closed or destroyed, because zpfm_close() releases every folder opened on it.
 */
#ifndef ZPF_FOLDER_MODEL_H
#define ZPF_FOLDER_MODEL_H

#include <QAbstractTableModel>
#include <QHash>
#include <QSet>
#include <QString>
#include <QVector>
#include <QTimer>
#include <QElapsedTimer>
#include <functional>
#include <memory>
#include <vector>
#include "../../abi/archive/zpfm_operation_identity.h"
#include "../../abi/display/zpfm_display.h"
#include "../../abi/display/zpfm_view.h"
#include "../../abi/navigation/zpfm_navigation.h"
#include "../../abi/options/zpfm_options.h"
#include "../../abi/commands/zpfm_command_gate.h"
#include "../../abi/commands/zpfm_command_plan.h"
#include "../../abi/tree/zpfm_tree.h"

#include "column_spec.h"
#include "engine_link.h"

// Linux only (inotify); this header is also compiled where it is absent.

// The panels' preferences before their first read: the core's defaults
// (zpf_panel_options with no reader).
inline ZpfPanelOptions zpfPanelDefaults() {
  ZpfPanelOptions options{};
  const char *failed = nullptr;
  zpf_panel_options(nullptr, &options, &failed);
  return options;
}

class ZpfFolderWatch;
class QDialog;
class QSocketNotifier;

class ZpfFolderModel : public QAbstractTableModel {
  Q_OBJECT

public:
  enum ExtraRoles {
    ItemIndexRole = Qt::UserRole, /* provider-order index shown by this row */
    PropIdRole,                   /* the column's ZPFM_ITEM_PROP_*, -1 when absent */
    ValueRole,                    /* raw seam value: qint64 bit pattern / QString / bool */
    GapReasonRole,                /* absent column's reason token, e.g. "Comment:not-in-abi" */
    SelOsRole,                    /* row is in the OS-selection set, bool */
    SelMarkedRole,                /* row is in the marked set, bool */
    SelFocusRole,                 /* row is the keyboard focus row, bool */
    DeletedRole,                  /* archive kpidIsDeleted, bool; absent stays invalid */
    MetadataIdRole,
    ValueKindRole,
    ValueErrorRole,
    IsFolderRole,  /* seam folder flag for native list-mode icons */
    TreeDepthRole, /* Tree view: the row's depth (0 at the top, ".." too); invalid elsewhere */
    TreeFlagsRole, /* Tree view: the row's ZPF_TREE_* flags; invalid elsewhere */
  };

  explicit ZpfFolderModel(QObject *parent = nullptr);
  ~ZpfFolderModel() override;
  bool autoRefresh() const { return autoRefresh_; }
  bool nameEdited = false; // a name is edited in the list: Auto Refresh waits
  // Every panel takes it until 7zpfm closes; false, with *error, when it
  // cannot be saved.
  bool setAutoRefresh(bool enabled, QString *error);
  // Reads the panels' preferences (zpf_panel_options) again; one that cannot
  // be read is said in the status line until they are read again.
  void loadDisplayOptions();
  const ZpfPanelOptions &panelOptions() const { return options_; }
  // A time and a size as the panel shows them (zpf_display_time, _size); the
  // time at a Time menu level, in UTC when the preference says so.
  QString timeText(quint64 ticks, int64_t precision, int64_t tail, int64_t level) const;
  static QString sizeText(quint64 value);
  // The status bar's parts (zpf_display_status): its result, or
  // ZPFM_ERR_NOT_SUPPORTED when there are none (an injected engine's folder).
  int64_t displayStatus(ZpfDisplayStatus *status) const;
  // The Copy dialog's information about these items of the listing, in the
  // core's words (zpf_transfer_info_text); empty for an injected engine's
  // folder, which is not the core's.
  QString transferInfo(const std::vector<int64_t> &items) const;
  bool moveFocusOnly(int64_t item, QString *error = nullptr);
  // The status line's warning: the lasting ones, the listing's own (why its
  // folder is empty, stale rows), the rows that could not be read, then what
  // Auto Refresh cannot watch, each kept apart and said together.
  QString refreshWarning() const;
  // Auto Refresh's own listing, which the folders history does not count.
  bool listedByTimer() const { return timerRefresh_; }
  // Information about Auto Refresh shown beside the selection count.
  QString refreshNotice() const { return refreshNotice_; }
  // The Auto Refresh watches; tests replace its registration boundary.
  ZpfFolderWatch &refreshWatch() { return *watch_; }
  // Whether Auto Refresh's listing is due (its timer runs): a seam the
  // scenario adapter reads, which nothing in the application does.
  bool refreshDue() const { return refreshTimer_.isActive(); }

  /* Negotiated link, borrowed context. No folder is opened here; open() does that.
   * Archive opens run on a worker with a context of their own; the model then
   * owns that context with its folder, and returns to the borrowed one when the
   * folder closes. One thread uses a context at a time. What was bound ends first, as
   * closeFolder() ends it; false, the old source kept, when its levels could not be left. */
  bool setSource(const ZpfEngineLink *link, ZpfmCtx *ctx);
  const ZpfEngineLink *engineLink() const { return link_; }

  /* Open a folder on the bound context (resetting whatever was open). Returns false with a
   * one-line reason when the seam refuses: a model that cannot enumerate is empty and says
   * so, never a model that pretends. */
  bool openFolder(const QString &absPath, QString *error);
  /* A path the user gave, opened as upstream binds a panel to it: reach is
   * ZPF_NAVIGATION_NEAREST or ZPF_NAVIGATION_START (zpfm_navigation.h). */
  bool openFolder(const QString &absPath, QString *error, int64_t reach);
  /* Whether the folder shown is listed flat. */
  bool flatView() const { return flat_; }
  /* Whether its items are named by their paths below the panel's folder, as Flat View and
   * Tree view name them (zpfm_flat.h). */
  bool pathNames() const { return flat_ || treeShown_; }
  /* The Flat View setting that applies where the panel is (zpf_flat_view): the archive one in an
   * archive, else the disk one (Volumes too); the menu's check. */
  bool flatSetting() const;
  /* Sets that setting and shows the folder again (in Volumes, which lists nothing flat, only the
   * setting changes). False, with the reason, when the folder could not be shown so: the setting
   * stays as it was. */
  bool setFlatView(bool enabled, QString *error, int64_t (*cancel)(void *) = nullptr, void *opaque = nullptr);
  // How long a listing runs before its window shows: opening an archive
  // ("Opening archive", whose Cancel asks first) and a Flat View listing on
  // disk ("Flat View", Cancel alone), ZPF_WAIT_WINDOW_MS. A test sets it to 0.
  static int waitWindowDelay;
  // Told of each "Opening archive" window as it is made, before its open
  // starts (the scenario adapter's; empty in the application).
  static std::function<void(QDialog *)> openingWindowMade;
  /* The archive setting, read at start and saved at close (zpf_flat_view_load). */
  bool flatArchive() const { return flatSettings_.archive != 0; }
  void setFlatArchive(bool on) { flatSettings_.archive = on ? 1 : 0; }
  /* Tree view (zpfm_tree.h), the list mode: each folder is listed as a tree, with the
   * panel's expansions, and Flat View does not apply (zpf_list_mode_flat). treeShown: the
   * folder shown is a tree (Volumes, and an injected engine's folders, are listed as
   * Details). */
  bool treeView() const { return treeMode_; }
  bool treeShown() const { return treeShown_; }
  /* Sets the mode and lists the folder again in it. False, with the reason, when the folder
   * could not be listed so: the mode stays as it was. */
  bool setTreeView(bool on, QString *error);
  /* A shown item's place in the tree (zpf_tree_item). */
  int64_t treeItem(int64_t item, ZpfTreeItem *out) const;
  /* Expands or collapses the item of a row (zpf_tree_expand, zpf_tree_collapse; all: Expand
   * All, Collapse All), cancel asked as folders are listed; Left and Right in Tree view
   * (zpf_tree_key). The rows are read again and the watches set again; the core's result. */
  int64_t treeChange(int64_t item, bool expand, bool all, int64_t (*cancel)(void *), void *opaque);
  int64_t treeKey(int64_t key, int64_t modifiers, const ZpfListGeometry &geometry, int64_t *showRow,
                  int64_t (*cancel)(void *), void *opaque);
  /* Whether a command that removes the items it acts on asks about selected items hidden in
   * collapsed folders first (zpf_tree_question): their count, 0 for no question; 0 with the read's
   * failure in *result when it cannot be read, and what asked stops there. */
  int64_t treeQuestion(const char *symbol, int64_t *result) const;
  /* Every mark cleared, as a command clears what it acted on (upstream's KillSelection):
   * in Tree view the hidden items' too; in alternative selection mode the selection stays
   * (zpf_display_clear). */
  void clearMarks();
  /* What the panel shows closed, its archive levels left first (leaveArchiveLevels(-1);
   * left: the window's close has left them already). false, with navigationResult()
   * and lastError() the reason and the panel as it was, when the leave could not
   * go on. */
  bool closeFolder(bool left = false);
  bool navigateTo(const QString &identity, QString *error, const QString &format = {}, int64_t reach = -1);
  /* A path from Places or Up: the nearest folder that opens, as upstream shows. */
  bool navigateNearest(const QString &path, QString *error);
  /* The same for a path as the core gives it (the path box's list). */
  bool navigateNearest(const QByteArray &path, QString *error);
  /* The path box's list as upstream drops it down (zpf_route_address_list): each
   * entry's kind (ZPF_ADDRESS_*), indent, text (Documents and Volumes in the
   * panel's words) and the path it opens. Empty for an injected engine, which has
   * no route. *volumes: why the volumes are missing (ZPFM_OK when listed).
   * Returns ZPFM_OK or the list's failure (out of memory). */
  struct AddressEntry {
    int64_t kind;
    int indent;
    QString text;
    QByteArray path;
  };
  int64_t addressList(QVector<AddressEntry> *out, int64_t *volumes) const;
  /* Alt+Left and Alt+Right (upstream's OnSetSubFolder): the panel opens the
   * focused folder of peer, the other panel, from a copy of peer's route
   * (zpf_route_copy), so a folder inside an archive peer has open is reached
   * as peer shows it. false with *error empty when peer's focused item is no
   * folder: nothing happens, as upstream. */
  bool openSubFolderOf(const ZpfFolderModel &peer, QString *error);
  using OperationIdentity = std::shared_ptr<const ZpfOperationIdentity>;
  // Copy ownership before starting a deferred operation; navigation cannot
  // retarget this snapshot. Null for filesystem/injected public-ABI engines.
  OperationIdentity operationIdentity() const;
  // Call only after a successful identity-bound commit. Does not retarget a
  // panel which navigated away while an external editor owned its snapshot.
  bool refreshAfterMutation(const OperationIdentity &committed, QString *error);
  /* Leaving nested archives above level keep (innermost first; -1 leaves all),
   * as upstream closes each level: levelLeaver follows the core's plan for the
   * route's levels it leaves (zpfLeaveArchiveLevels). Without levelLeaver
   * nothing is asked, and a changed level is left as No leaves it. Returns
   * ZPFM_OK once they are left, or the failure of a plan that could not go on
   * (out of memory): the levels stay held and shown, and the move or the close
   * stops there. */
  int64_t leaveArchiveLevels(int keep);
  static std::function<int64_t(ZpfRoute *route, int64_t leaving)> levelLeaver;
  /* An archive opened with a type, or inside another archive. */
  bool inspection() const;
  bool placesAvailable() const;
  int64_t places(int64_t kind, QStringList *out) const;
  int64_t setBookmark(int slot);
  // Folders History through the route (zpf_route_visit): a listing, Auto
  // Refresh's, or the panel hidden or shown again (2 Panels; hidden before
  // its first listing when 7zpfm starts with one panel).
  int64_t visitHistory(int64_t event);
  void setShown(bool shown);
  // The last folder Folders History could not keep (empty once one is kept),
  // which the window says once it has its menus.
  QString historyFailure() const { return historyFailure_; }
  int64_t replaceHistory(const QStringList &paths);
  // Folders History as the process keeps it, saved at Exit
  // (zpf_places_history_save), as upstream's CApp::Save.
  int64_t saveHistory();

  /* -------- navigation. Identity flows from folder props only; the address
   * text is display-derived (a path typed into the path box opens as a path the
   * user gave). A failed navigation leaves the old
   * folder open and untouched (props, order, triple), and names the reason. -------- */
  QString folderPath() const; /* prop 100 identity, canonical reopenable path; empty when closed */
  /* What the panel saves as its folder when 7zpfm closes (ZPF_ROUTE_RESTORE): in an archive, the
   * folder holding it, as upstream's CApp::Save. */
  QString restorePath() const;
  /* The path the free-space line is for (zpf_space_path); an injected engine's folder path. */
  QString spacePath() const;
  bool hasParent() const;      /* prop 101 answers STR (KIND_NONE at the virtual top) */
  QString parentPath() const;  /* prop 101 as STR; empty when NONE or closed */
  QString titleText() const;   /* the main window's title for this folder (ZPF_ROUTE_TITLE) */
  QString addressText() const; /* display text from props 100+103 only: identity + '/'
                                 * (identity itself at '/'; Volumes for the virtual top). Backslash flavour in the reference
                                 * shots is Win32 convention; POSIX '/' — recorded divergence. */
  /* Volumes child identity = item PATH. Other providers: join(folder PATH, item NAME); the engine classifies
   * dir-vs-archive exactly like zpfm_folder_open (dir wins, then archive). Entering a
   * non-archive file is a refusal naming the engine result. */
  bool enterRow(int row, QString *error);
  /* An item of the folder shown by its NAME: a folder entered, a file opened
   * as an archive with format ("" automatic, "*" one level, "#" the parser). */
  bool enterItem(const QString &name, bool folder, const QString &format, QString *error);
  /* An archive item's NAME as the panel shows it, and as a copy out of the
   * archive writes it (zpf_archive_name); a name on disk as it is. A name
   * that cannot be made, out of memory included (it is as long as the
   * archive's), is empty with why in *result, and what asked stops there.
   * Without result the name is for the view: the view is then left unlisted,
   * the status line saying why (Refresh lists the folder again), once what
   * Qt is drawing has returned. */
  QString shownName(const QString &name, int64_t *result = nullptr) const;
  QString writtenName(const QString &name, int64_t *result) const;
  /* An archive item's name in another form (zpf_archive_name's direction),
   * for a frontend file that names what an export wrote too: empty with why
   * in *result when it cannot be made, out of memory included. */
  static QString archiveName(const QString &name, int64_t direction, int64_t *result);
  int64_t navigationResult() const { return navigation_result_; }
  int navigationPasswordPrompts() const { return navigation_prompts_; }
  /* Why the last navigation's file did not open as an archive, in upstream's
   * words (the type it was expected to be and its errors), or empty. */
  QString navigationOpenErrors() const { return navigation_open_errors_; }
  // The engine's detail of the last navigation that failed (zpfm_last_message),
  // which an open's failure adds (zpf_open_failure_text), and the path the
  // route's open of it named: empty unless the route open itself failed (a
  // refusal before or after it says its own words).
  QString navigationDetail() const { return navigation_detail_; }
  QString navigationFailed() const { return navigation_failed_; }
  /* Shows what upstream shows after a panel opens an archive with a level it
   * could not open (GetFolderError). Without it nothing is shown. */
  static std::function<void(const QString &text)> openErrorShower;
  /* Open PARENT; at the virtual top (PARENT KIND_NONE) refuses "no-parent". */
  bool goUp(QString *error);

  bool isOpen() const { return folder_ != nullptr; }
  QString lastError() const { return last_error_; }

private:
  int64_t navigation_result_ = ZPFM_ERR_INTERNAL;
  int navigation_prompts_ = 0;
  QString navigation_open_errors_;
  QString navigation_detail_, navigation_failed_;
  // The archive's open errors (zpf_open_errors_text), with *result the read's
  // failure (ZPFM_OK otherwise).
  QString openErrorsText(ZpfmCtx *ctx, ZpfmFolder *folder, int64_t *result) const;
  void showOpenErrors();

public:
  /* -------- engine state, always read through the seam -------- */
  /* ZPFM_PROVIDER_*, -1 when closed/unanswered; result, when given, the read's
   * failure (ZPFM_OK when closed) */
  int64_t providerKind(int64_t *result = nullptr) const;
  bool readOnly() const;           /* folder prop 107; FALSE when unanswered */
  int64_t sortId() const;          /* folder prop 104, -1 when unanswered */
  bool sortAscending() const;      /* folder prop 105 */
  bool sortRaw() const;            /* folder prop 106 */
  int sortIndicatorColumn() const; /* column showing sortId(), -1 if none */
  Qt::SortOrder sortIndicatorOrder() const;
  /* zpfm_last_message() of the bound context, or "": also when it cannot be read, *result (may be
   * null) then saying why. */
  QString folderErrorText(int64_t *result = nullptr);

  /* -------- column table -------- */
  const ZpfColumnTable *columnTable() const { return table_; } /* NULL until an open succeeds */
  const ZpfColumn *columnAt(int section) const;                /* NULL when closed or out of range */
  QStringList gapLines() const;                                /* per-absent-column tokens, table order */

  /* -------- QAbstractItemModel -------- */
  int rowCount(const QModelIndex &parent = QModelIndex()) const override;
  int columnCount(const QModelIndex &parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
  Qt::ItemFlags flags(const QModelIndex &index) const override;

  /* Delegates to zpfm_folder_resort() and re-reads. An absent column has no sort id, so it
   * is refused, not ignored; the reason goes to lastError(). */
  void sort(int column, Qt::SortOrder order) override;
  /* Same path with explicit seam arguments (ZPFM_SORT_* values). */
  bool canSort(int64_t sortId) const;
  bool resortTo(int64_t sortId, int64_t ascending, int64_t raw, QString *error);
  /* Header-click entry: one resort with ZPFM_SORT_DEFAULT, so the upstream
   * toggle/default-direction rule stays the engine's. An absent column is refused by name,
   * never ignored; refusal changes nothing. */
  bool resortDefault(int column, QString *error);
  /* Reopen the enumeration; preserve sort and surviving selection by relative name. */
  bool refresh(QString *error, const QString &focus = {}, bool created = false, bool alternative = false);

  /* An item's comment as its archive holds it (zpf_archive_get_comment), whatever its length;
   * false when it cannot be read. The tests' reader of what Comment wrote: the command itself
   * reads the comment through its plan (ZPF_COMMENT_PLAN_READ). */
  bool itemComment(int64_t item, QString *text) const;
  /* An item's NAME, its operation identity: empty, *result ZPFM_OK, when the engine gives none;
   * empty with the read's failure in *result when it cannot be read, out of memory included (a
   * name is as long as the archive's), and what asked stops there. Without result a failure is
   * empty too. */
  QString itemName(int64_t item, int64_t *result = nullptr) const {
    ZpfmProp p{};
    const int64_t r = folder_ ? zpf_read_text(propText_, &p, ZPF_CALL(link_, folder_get_item_prop), folder_,
                                              item, ZPFM_ITEM_PROP_NAME)
                              : ZPFM_OK;
    if (result)
      *result = r;
    if (!folder_ || r != ZPFM_OK || p.kind != ZPFM_KIND_STR)
      return {};
    return QString::fromUtf8(p.v.str);
  }
  int64_t itemIndexAt(int row) const; /* order-vector read; -1 out of range/closed or ".." */
  /* The item's IS_FOLDER, false when the engine gives none; false with the read's failure in *result
   * when it cannot be read, and what asked stops there. */
  bool itemIsFolder(int64_t item, int64_t *result) const;
  /* Every item listed, those Tree view hides too; 0 with the read's failure in *result when it cannot
   * be counted. */
  int64_t itemCount(int64_t *result) const;
  int rowOfItem(int64_t item) const; /* inverse order-vector scan; -1 when absent */
  /* Upstream's ".." item (Show ".." item, zpf_display_parent): row 0 before
   * the items in a folder that has a parent; it shows no item, takes the
   * focus and a selection but never a mark. */
  bool parentRow(int row) const { return dots_ && row == 0; }
  bool parentFocused() const;      /* ".." has the focus */
  bool parentSelected() const;     /* ".." is selected */
  int focusRow() const;            /* the focused row, ".." included; -1 for none */
  bool rowSelected(int row) const; /* the row is selected, ".." included */

  /* -------- selection tri-state, core-owned, model is pass-through.
   * The seam keeps focus / OS selection / marked separately (see zpfm.h); this
   * model exposes reads and applies only — it stores no selection bit itself
   * (rule 3: nothing is cached that the seam can re-read). The view projects
   * these reads; it is never the other way round. -------- */
  const ZpfColumnTable *columnCatalog() const;
  static QString columnCaption(const ZpfColumn &column);
  // View (F3) on disk, as upstream's EditItem: the totals of each folder
  // among the operated items, counted with a progress window that shows
  // after half a second (zpf_metadata_scan_operated); a failure is said over
  // parent. False when there are none to count.
  bool countOperatedFolders(QWidget *parent);
  int64_t columnSortId(int64_t stateId) const;
  int64_t commandState(int64_t index, bool wired, int64_t *reason, int64_t flags = 0) const {
    if (!link_ || !(link_->caps & ZPFM_CAP_COMMANDS))
      return ZPFM_ERR_NOT_SUPPORTED;
    return ZPF_CALL(link_, command_state)(index, folder_, flags | (wired ? ZPFM_CMD_WIRED : 0), reason);
  }
  // What a command needs here, as the core decides it for every frontend
  // (commands/zpfm_command_gate.h); the engine is linked in.
  int64_t commandGate(const char *symbol, int64_t flags, int64_t *reason, int64_t *detail) const;
  // A command's plan for this panel's folder, other's the other panel's
  // (nullptr with one panel shown): zpf_command_plan, with the folder's path
  // as the panel shows it (or argument, where the command's plan takes one of
  // its own), this panel 0 to it and the other 1, and the input's flags,
  // items and result where the command's plan takes them.
  int64_t commandPlan(const char *symbol, const ZpfFolderModel *other, ZpfTextLookup lookup, void *user,
                      ZpfCommandPlan **plan, ZpfPlanStep *step, int64_t flags = 0,
                      const char *const *items = nullptr, int64_t count = 0, int64_t result = ZPFM_OK,
                      const char *argument = nullptr) const;
  // The same for a whole menu bar, the folder read once (zpf_command_gates).
  int64_t commandGates(int64_t count, const char *const *symbols, const int64_t *flags, int64_t *results,
                       int64_t *reasons, int64_t *details) const;
  // What this archive view can change (zpf_archive_write_state); nothing is
  // opened.
  int64_t writeState(int64_t *caps, int64_t *reason) const;
  // The 7-Zip submenu for the operated items (zpf_sevenzip_menu): the 7-Zip
  // page's items (flags) and ZPF_SEVENZIP_* mode.
  int64_t sevenZipMenu(ZpfSevenZipMenu **menu, int64_t *reason, int64_t flags, int64_t mode) const;
  // What a context menu opening now is for (zpf_context_source): the folder and
  // its operated items, or the items names gives (a desktop's selection);
  // null when it cannot be read, *result saying why. check is whether an entry
  // may run now (zpf_context_source_check).
  std::shared_ptr<ZpfContextSource> contextSource(const QStringList &names = {},
                                                  int64_t *result = nullptr) const;
  int64_t contextCheck(const ZpfContextSource *source) const;
  bool propertiesAvailable() const { return folder_ && link_ && (link_->caps & ZPFM_CAP_PROPERTIES); }
  int64_t propertiesSnapshot(ZpfmProperties **out) const;
  bool columnsAvailable() const { return folder_ && link_ && (link_->caps & ZPFM_CAP_COLUMNS); }
  /* The columns shown, in their order, then the hidden ones: the panel's view (zpf_view_columns)
   * for the linked engine, else the engine's record. */
  int64_t loadColumns(QVector<ZpfmColumnState> *state) const;
  /* The panel's view (zpfm_view.h) remembers the columns and sort of each folder type; an injected
   * engine has none. toggle: the column menu's choice (a column shown goes last; hiding the one
   * sorted by sorts by Name). arrange: the shown columns, in the order shown, with their widths.
   * *saved: the store's failure, the change holding; out of memory there ends 7zpfm at the
   * fatal exit. */
  bool hasView() const { return view_ != nullptr; }
  int64_t toggleColumn(int64_t stateId, int64_t *saved);
  int64_t arrangeColumns(const QVector<ZpfmColumnState> &shown, int64_t *saved);
  int64_t saveColumns(const QVector<ZpfmColumnState> &state) const;
  void projectColumns(const QVector<ZpfmColumnState> &state);
  bool selAvailable() const; /* folder open AND engine answers ZPFM_CAP_SELECTION */
  /* focus item index, -1 when none/refused; the read's failure in *result (ZPFM_OK while selection is
     unavailable), and what asked stops there: a focus that cannot be read is no absent one. */
  int64_t selFocus(int64_t *result = nullptr) const;
  bool selApply(int64_t op, int64_t arg, QString *error);
  int64_t displayKey(int64_t key, int64_t modifiers, const ZpfListGeometry &geometry, int64_t *showRow);
  int64_t displayPress(int64_t row, int64_t modifiers, bool alternative);
  int64_t displayRightPress(int64_t row, bool alternative);
  int64_t displayBand(int64_t phase, const std::vector<int64_t> &rows,
                      int64_t modifiers); /* zpf_display_band */
  bool selTypeAvailable() const;
  bool selType(bool select, bool alternative, QString *error);
  bool selMask(const QString &mask, bool select, QString *error);
  /* -1 when refused or unavailable; the count's failure in *result (ZPFM_OK while selection is
     unavailable), and what asked stops there: a count that cannot be read is no empty selection. */
  int64_t selCount(int64_t what, int64_t *result = nullptr) const;
  bool selContains(int64_t what, int64_t item) const;
  /* -1 out of range/refused; the read's failure in *result (ZPFM_OK while selection is unavailable),
     and what asked stops there. */
  int64_t selItemAt(int64_t what, int64_t pos, int64_t *result = nullptr) const;
  /* The whole selection in item order, copied at once (zpf_display_selection); none, with the
     read's failure in *result (out of memory for a list that cannot be held too), when it cannot be
     read, and what asked stops there. Prefer these to per-position loops: item counts come from
     archives. */
  QVector<int64_t> selItems(int64_t what, int64_t *result) const;
  /* The selection's NAMEs (itemName): none, with the read's failure in *result, when the selection
   * or one name cannot be read, and what asked stops there. */
  QStringList selNames(int64_t what, int64_t *result = nullptr) const;
  QVector<int> rowsOfItems(const QVector<int64_t> &items) const; /* -1 when absent */

signals:
  void selectionChanged();
  void sortChanged();
  void refreshStateChanged();
  /* Emitted after the open folder (or its absence) changed: open, navigate, close.
   * Chrome (address text, up button) re-reads through the seam when it hears this. */
  void folderChanged();
  // A folder that could not be kept in Folders History, said by the window.
  void historyFailed(const QString &message);

private:
  std::unique_ptr<ZpfFolderWatch> watch_;
  std::unique_ptr<QSocketNotifier> watchNotifier_; // Qt's watch of watch_'s descriptor
  QTimer refreshTimer_;
  bool autoRefresh_ = true;
  ZpfPanelOptions options_ = zpfPanelDefaults();
  QString optionsWarning_; // a preference that could not be read
  QString historyFailure_;
  void visited(int64_t result);
  // The warnings that stay while the panel moves: the preferences', then
  // Auto Refresh's or the display settings'.
  QString lastingWarning() const;
  void readPanelOptions();
  void selectionMoved();
  bool refreshing_ = false;
  bool counting_ = false; /* View (F3) counting folder totals */
  bool timerRefresh_ = false;
  bool navigating_ = false;
  QString refreshWarning_;
  // Rows that could not be read or shown (unlistView, Tree view's rows read
  // again): said until they are read again or the folder is listed.
  QString displayWarning_;
  // Why the view is to be unlisted (unlistView), ZPFM_OK once it was or was
  // listed again.
  mutable int64_t unlistWhy_ = 0;
  // A value the view drew that could not be read: the view is left unlisted,
  // the status line saying why (Refresh lists the folder again), once what Qt
  // is drawing has returned.
  void unlistView(int64_t why) const;
  QString refreshNotice_;
  // What Auto Refresh cannot watch, as the last rebuildWatches said it, or
  // that reading the watch failed: replaced at each.
  QString watchWarning_;
  // The listing whose watches rebuildWatches sets next, from its start;
  // invalid once they are set.
  QElapsedTimer listing_;
  QString settingsWarning_;
  void rebuildWatches();
  // Watches the folder request will show before it is listed.
  void armWatches(const ZpfRouteRequest *request);
  // armWatches has set watches that rebuildWatches has not yet replaced.
  bool preArmed_ = false;
  void scheduleRefresh();
  int64_t providerKindFor(ZpfmFolder *folder, int64_t *result = nullptr) const;
  /* Navigate without losing the current folder on failure; persists the sort triple
   * across the move (panel-level state upstream). */

  // Where the panel is (zpfm_navigation.h), and the identity of the archive
  // view it shows.
  ZpfRoute *route_ = nullptr;
  OperationIdentity shown_;
  // An injected engine's file opened with a type, and that type.
  QString inspectionFormat_, inspectionRoot_;
  bool nativeIdentities() const;
  OperationIdentity captureIdentity(ZpfmFolder *folder, int64_t provider, int64_t *failure) const;
  ZpfRouteRequest routeRequest(int64_t kind, const QByteArray &text, const QByteArray &format, int64_t reach,
                               bool folder) const;
  // from: the route to open the request from instead of this panel's (a copy
  // of the other panel's); the levels this panel leaves are its own.
  bool go(const ZpfRouteRequest &request, const QString &shown, QString *error,
          const ZpfDisplayState *state = nullptr, const ZpfRoute *from = nullptr);
  bool goPlain(const ZpfRouteRequest &request, const QString &shown, QString *error,
               const ZpfDisplayState *state);
  bool show(ZpfmFolder *folder, std::shared_ptr<ZpfmCtx> next, ZpfRoute *reached, QString *error,
            const ZpfDisplayState *state);
  QString routeText(int64_t field) const;
  QString folderProp(int64_t prop) const;
  // A name of the new listing that cannot be read marks nothing and leaves
  // the view unlisted (unlistView): its failure is the result, as is a mark
  // the engine refuses, which ends the marking.
  int64_t keepPlainMarks(const QSet<QString> &marked, const QString &focus, bool select, bool alternative);
  static QString identityText(const OperationIdentity &, int64_t field);
  bool readVector(ZpfmFolder *folder, QVector<int64_t> *out, int64_t *out_num, QString *error,
                  int64_t *result = nullptr);
  void applyVector(const QVector<int64_t> &next, int64_t next_num);
  /* An item's value, invalid when the engine gives none; one that cannot be read, out of memory
   * included (a name, a comment or a path is as long as the archive's), is invalid with why in
   * *result. Without result the value is for the view, which is then left unlisted (unlistView). */
  QVariant readValue(int64_t item_index, int64_t prop, int64_t *result = nullptr) const;
  /* The view's columns, the shown ones first (zpf_view_columns). The read fails at run time only
   * for memory, a small one outside any operation (the folder type's columns): that takes the
   * fatal exit, as a projection the core no longer has must not be shown. */
  static int64_t viewColumns(const ZpfView *view, QVector<ZpfViewColumn> *out);

  struct MetadataColumns;
  std::shared_ptr<MetadataColumns> metadata_;
  ZpfView *view_ = nullptr;
  int64_t metadataIdOf(int64_t stateId) const;
  // The folder's columns; null with why in *error and *failure when they
  // cannot be read.
  std::shared_ptr<MetadataColumns> prepareMetadata(ZpfmFolder *, int64_t, QString *error, int64_t *failure);
  QVariant metadataValue(int64_t item, const ZpfColumn &, int role) const;
  const ZpfEngineLink *link_;
  // The context of the open folder: the borrowed base context, or a worker
  // context the model owns. ctx_ is ctxRef_.get().
  using ContextRef = std::shared_ptr<ZpfmCtx>;
  ContextRef baseCtx_, ctxRef_;
  ZpfmCtx *ctx_;
  void useContext(ContextRef next);
  // The engine's detail on ctx (zpfm_last_message), as long as the engine
  // made it: empty when there is none, or with why in *result when it cannot
  // be read.
  QString messageText(ZpfmCtx *ctx, int64_t *result);
  bool flat_ = false;
  // Tree view: the panel's expansions for the session (null when it could not be made),
  // the mode, and whether the folder shown is a tree.
  ZpfTree *tree_ = nullptr;
  bool treeMode_ = false;
  bool treeShown_ = false;
  // The rows of a folder whose tree changed in place, read again.
  void treeChanged();
  // Flat View for folders on disk and for archives, as upstream's
  // _flatModeForDisk and _flatModeForArc.
  ZpfFlatView flatSettings_{0, 0};
  int64_t (*flatCancel_)(void *) = nullptr;
  void *flatCancelData_ = nullptr;
  ZpfmFolder *folder_;
  const ZpfColumnTable *table_;
  QVector<ZpfColumn> columns_;
  QVector<int64_t> order_; /* display position -> provider item index (rule 1) */
  bool dots_ = false;      /* ".." is row 0 and order_ starts at row 1 */
  bool parentOf(ZpfmFolder *folder, ZpfRoute *reached, int64_t *failure);
  /* The rows' items, order_'s size: in Tree view the shown ones, and an item's index can pass
   * it there. */
  int64_t num_items_;
  QString last_error_;
  mutable std::string propText_;     /* property text buffer, reused on the model thread */
  mutable std::string metadataText_; /* metadata value buffer, reused on the model thread */
};

#endif /* ZPF_FOLDER_MODEL_H */
