/* folder_view.h — thin QTableView adapter (defaults, header-click sort, enter/up navigation).
 *
 * A section click is a request, not a sort: it calls ZpfFolderModel::resortDefault() — one
 * zpfm_folder_resort with ZPFM_SORT_DEFAULT, so the upstream toggle/default-direction rule
 * stays engine-side — and then paints whatever triple the engine reports. Qt's own sorting
 * machinery (QTableView::setSortingEnabled) stays off: its first-click-ascending rule is not
 * 7zFM's, and the indicator is synced from the seam, never from header-internal state.
 *
 * Navigation is the same shape: Enter/Return and a row double-click ask the model to
 * open the current row's child identity; Backspace (IDM_OPEN_PARENT_FOLDER in the reference
 * accelerator table) asks it to open PARENT. The view computes no paths: identity, refusal
 * text and the order of rows all come from the model and, through it, the seam.
 *
 * The view also holds the selection projector. The tri-state (keyboard focus / OS selection /
 * marked set) lives in the core behind the seam; this view is a one-way projection of it:
 * every left-click and every navigation key becomes a request to the core's display
 * (zpf_display_press, zpf_display_key), and
 * the QItemSelectionModel + current index are then rewritten FROM the seam, never read
 * as authority. Qt's built-in mouse/keyboard selection mutation is unreachable when the
 * engine answers ZPFM_CAP_SELECTION: mousePressEvent and the navigation keys are consumed
 * here. Without the caps bit the listing is disabled and its tooltip and status say the
 * operation is not supported, never the capability's name; there is no Qt-owned fallback.
 */
#ifndef ZPF_FOLDER_VIEW_H
#define ZPF_FOLDER_VIEW_H

#include <QElapsedTimer>
#include <QTableView>
#include <QTimer>
#include <functional>
#include <vector>
class QLineEdit;
class QRubberBand;
#include "zpfm.h"

class ZpfFolderModel;
class QMenu;
class QKeyEvent;
class QKeySequence;
class QString;
struct ZpfEngineLink;
struct ZpfKeyRow;
// The core's key table (zpf_key_layout_row): a menu hint's or a row's key as
// a shortcut, the Grey keys the numpad's; a command's first key; and the row
// a key press is, a single character as it is typed: 1 when the press is the
// row's key, 2 when it is the key held with modifiers the row allows too
// (its also), 0 when no row is the key.
QKeySequence zpfHintKey(const QString &hint);
QKeySequence zpfCommandKey(const char *symbol);
Qt::KeyboardModifiers zpfKeyModifiers(const char *words);
int zpfKeyRow(const QKeyEvent *key, ZpfKeyRow *row);

class ZpfFolderView : public QTableView {
  Q_OBJECT

public:
  explicit ZpfFolderView(QWidget *parent = nullptr);

  /* Installs the model, applies its profile's first-run widths in logical pixels, and
   * wires sectionClicked -> engine resort. The indicator then mirrors the engine triple
   * (initially the fresh-state triple of the open folder). */
  void setFolderModel(ZpfFolderModel *model);
  void loadOptions(const ZpfEngineLink *);

  QMenu *createColumnMenu();
  QString columnSettingsError() const { return column_error_; }

  enum ListMode {
    LargeIcons,
    SmallIcons,
    List,
    Details,
    Tree // 7zpfm's own (zpfm_tree.h): Details' geometry, the folder listed as a tree
  };
  ListMode listMode() const { return mode_; }
  void setListMode(ListMode mode);
  // Details and Tree view: the table's own rows, columns and header.
  bool detailsLayout() const { return mode_ == Details || mode_ == Tree; }
  QRect visualRect(const QModelIndex &index) const override;
  QModelIndex indexAt(const QPoint &point) const override;
  void scrollTo(const QModelIndex &index, ScrollHint hint = EnsureVisible) override;
  QSize modeCellSize() const;
  QStyleOptionViewItem modeStyleOption(const QModelIndex &index) const;
  int modeStride() const;
  QList<QAction *> modeActions() const { return mode_actions_; }

  /* Tree view: the row whose indicator is at point (an item's folder that expands), or -1. */
  int treeIndicatorAt(const QPoint &point) const;
  /* Expands or collapses a row's folder, all of it below for Expand All and Collapse All,
   * with a progress window and its Cancel; a failure is said. True when it changed. */
  bool changeTree(int row, bool expand, bool all);
  /* How long a tree change runs before its progress window shows (ms); 0 shows it at once. */
  static int treeProgressDelay;

public slots:
  /* Backspace / up-button entry: model goUp(); refusal is named on stderr, never silent. */
  void navigateUp();
  /* Enter / double-click entry: enter the row under the current index (no current row is
   * a named refusal, matching the reference FM acting on the cursor row). */
  void enterCurrent();

public:
  // Installed by the window dispatcher; model-only probes retain internal navigation.
  std::function<bool(int)> openRow;
  // Tab and Shift+Tab, as upstream's OnTab: the window moves to the other
  // panel's list, or with one panel does nothing. Unset: Qt's focus chain.
  std::function<void()> tabPressed;
  // Alt+Up, and Alt+Left or Alt+Right: the other panel opens this panel's
  // folder, or its focused folder (upstream's OnSetSameFolder and
  // OnSetSubFolder; the argument is true for the focused folder). The focus
  // stays. Unset: nothing.
  std::function<void(bool)> otherPanelPressed;
  bool enterRowAt(int row);
  /* Rename's field over the name of its item in the list, as upstream's list
   * edits it (LVS_EDITLABELS): Enter, Tab or leaving it renames, Escape keeps
   * the name, and so does a name left as it was; a list made again under it
   * ends it. done is called with the name typed once the event that ended the
   * edit is done, a click on another row included. */
  void editName(const QString &name, const std::function<void(const QString &)> &done);
  void endNameEdit(bool rename);
  // A click on the focused name of a list that had the focus, no double click.
  std::function<void()> nameClicked;
  /* Re-project focus/OS selection from the seam (public: the panel and tests drive it
   * after any core-side change that emitted no model signal). */
  void syncSelFromCore();

signals:
  /* After any navigation attempt that changed the open folder (model folderChanged
   * passthrough) — chrome re-reads the seam, never caches. */
  void folderNavigated();
  /* After any accepted sel apply + re-projection: status/roles re-read the seam. */
  void selectionSynced();
  // A failure the panel says in its status line (a column change that cannot
  // be saved, a sort the model refuses).
  void statusFailed(const QString &message);
  void optionsLoaded();

protected:
  void paintEvent(QPaintEvent *event) override;
  void updateGeometries() override;
  void scrollContentsBy(int dx, int dy) override;
  void wheelEvent(QWheelEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  bool focusNextPrevChild(bool next) override;
  bool eventFilter(QObject *watched, QEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void focusInEvent(QFocusEvent *event) override;
  void focusOutEvent(QFocusEvent *event) override;
  void hideEvent(QHideEvent *event) override;

public:
  /* A press at point lands on an item: its row's Name cell, or with Full row
   * select on any cell of it, or in the other modes its cell. Elsewhere a
   * drag starts the selection band (upstream's list view marquee). */
  bool onItemAt(const QPoint &point) const;

public slots:
  /* Routed to the seam when selection is live (ZPFM_SEL_OP_SELECT_ALL), so callers
   * like QAbstractItemView::selectAll on Ctrl+A cannot bypass the tri-state.
   * clearSelection is a nonvirtual Qt slot; callers use this concrete adapter. */
  void selectAll() override;
  void clearSelection();
  void syncSortIndicator();

private slots:
  void onSectionClicked(int section);
  void onRowDoubleClicked(const QModelIndex &index);

private:
  void refreshProfile();
  void loadColumnProfile();
  void applyColumnProfile();
  void toggleColumn(int64_t id);
  void saveColumnWidth(int section, int width);
  void arrangeColumns();
  void applyHeaderOrder();
  QRect nameRect(const QModelIndex &index) const;
  QLineEdit *nameEdit_ = nullptr;
  std::function<void(const QString &)> nameDone_;
  QString nameShown_;
  QTimer nameTimer_; // from a click on the name to its edit
  QElapsedTimer focused_;
  bool nameClick_ = false;
  bool arrange_pending_ = false;
  void columnFailure(int64_t result);
  QVector<ZpfmColumnState> column_state_;
  bool syncing_columns_ = false;
  QString column_error_;
  /* Navigation-key translation: maps arrow/Home/End/Page keys to the target
   * display row and applies MOVE or SHIFT_MOVE. Returns true when consumed. */
  bool handleSelKey(QKeyEvent *event);
  /* A tree change (zpfm_tree.h) run with its progress window: name is the folder's, run
   * gets the cancel callback. A failure other than a cancel is said. */
  int64_t runTree(const QString &name, const std::function<int64_t(int64_t (*)(void *), void *)> &run);

  ZpfFolderModel *model_;
  bool syncing_sel_;
  // While the view asks the model for a change, the model's selectionChanged
  // is not relayed: the view shows and announces the change once it is done.
  bool asking_ = false;
  bool singleClick_ = false;
  bool alternativeSelection_ = false;
  QPoint pressPosition_;
  int pressedRow_ = -1;
  /* The selection band (zpf_display_band): armed by a press off an item,
   * dragged from bandOrigin_ (content coordinates) with the press's keys. */
  QPoint contentPos(const QPoint &point) const;
  std::vector<int64_t> bandRows(const QRect &content) const;
  void moveBand(const QPoint &point);
  void endBand();
  bool bandArmed_ = false;
  bool banding_ = false;
  QPoint bandOrigin_, bandLast_;
  int64_t bandModifiers_ = 0;
  QRubberBand *band_ = nullptr;
  QTimer *bandScroll_ = nullptr;
  ListMode mode_ = Details;
  QList<QAction *> mode_actions_;
  bool updating_geometry_ = false;
  // List's and Small Icons' cell width, from the widest name in the font it
  // was measured in (updateGeometries); measured again once the rows or
  // their names change (setFolderModel).
  int mode_label_width_ = 128;
  bool mode_labels_measured_ = false;
  QFont mode_label_font_;
};

#endif /* ZPF_FOLDER_VIEW_H */
