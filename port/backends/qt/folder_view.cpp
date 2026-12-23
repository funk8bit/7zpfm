#include "localisation.h"
/* folder_view.cpp — Qt view mechanics, with all column data owned by column_spec.*.
 *
 * Click path, stated exactly once: click -> model resortDefault (engine decides the
 * direction) -> indicator re-synced from the engine triple. The view never computes a
 * direction, never consults Qt's indicator state to pick one, and never lets a refusal
 * pass silently: the reason goes to stderr and the header keeps showing the truth. */
#include "folder_view.h"
#include "commands/zpfm_command_gate.h"
#include <QRubberBand>
#include <QTimer>

#include <QHeaderView>
#include <QMenu>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QScrollBar>
#include <QItemSelectionModel>
#include <QActionGroup>
#include <QPainter>
#include <QElapsedTimer>
#include <QProgressDialog>
#include <QScopedValueRollback>
#include <QStyleOptionViewItem>

#include <stdio.h>
#include <cstring>

#include "engine_error.h"
#include "folder_model.h"
#include "hover_select.h"
#include "plain_message.h"
#include "row_delegate.h"
#include "native_display.h"

ZpfFolderView::ZpfFolderView(QWidget *parent) : QTableView(parent), model_(nullptr), syncing_sel_(false) {
  auto *group = new QActionGroup(this);
  // Upstream's four list modes, then Tree view, 7zpfm's own (Ctrl+5), their
  // keys the core's table's.
  const char *symbols[] = {"IDM_VIEW_LARGE_ICONS", "IDM_VIEW_SMALL_ICONS", "IDM_VIEW_LIST",
                           "IDM_VIEW_DETAILS", "ZPF_VIEW_TREE"};
  const char *labels[] = {QT_TRANSLATE_NOOP("7zpfm", "Large Icons"),
                          QT_TRANSLATE_NOOP("7zpfm", "Small Icons"), QT_TRANSLATE_NOOP("7zpfm", "List"),
                          QT_TRANSLATE_NOOP("7zpfm", "Details"), QT_TRANSLATE_NOOP("7zpfm", "Tree View")};
  for (int i = 0; i < 5; ++i) {
    auto *action = new QAction(zpfTr(labels[i]), group);
    action->setCheckable(true);
    action->setChecked(i == Details);
    action->setShortcut(zpfCommandKey(symbols[i]));
    action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(action);
    mode_actions_.append(action);
    connect(action, &QAction::triggered, this, [this, i]() { setListMode(ListMode(i)); });
  }
  setProperty("fullRow", zpfPanelDefaults().full_row != 0); // until the preferences are read
  setItemDelegate(new ZpfRowDelegate(this));
  nameTimer_.setSingleShot(true);
  connect(&nameTimer_, &QTimer::timeout, this, [this] {
    if (nameClicked)
      nameClicked();
  });
  // As a click on the row, and with nothing held as a right press, which
  // keeps a selection the row is in and changes no mark.
  new ZpfHoverSelect(
      this,
      [this](const QPoint &at) {
        return singleClick_ && !nameEdit_ && model_ && model_->selAvailable() && onItemAt(at) ? indexAt(at).row()
                                                                                              : -1;
      },
      [this](int row, Qt::KeyboardModifiers held) {
        const int64_t modifiers = (held & Qt::ShiftModifier ? ZPF_KEY_SHIFT : 0) |
                                  (held & Qt::ControlModifier ? ZPF_KEY_CTRL : 0);
        const QScopedValueRollback<bool> asking(asking_, true);
        const int64_t r = modifiers && !alternativeSelection_
                              ? model_->displayPress(row, modifiers, false)
                              : model_->displayRightPress(row, alternativeSelection_);
        if (r != ZPFM_OK)
          fprintf(stderr, "zpf-view sel refused: %s\n", zpfEngineError(r).toUtf8().constData());
        syncSelFromCore();
        emit selectionSynced();
      });
  setSelectionMode(QAbstractItemView::NoSelection);
  setSortingEnabled(false); /* Qt's click rule is not 7zFM's; clicks go through the seam */
  // Columns are dragged into another order, as upstream's list allows; the
  // panel's view keeps it for the folder type.
  horizontalHeader()->setSectionsMovable(true);
  horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
  horizontalHeader()->setSectionsClickable(true);
  connect(horizontalHeader(), &QHeaderView::sectionClicked, this, &ZpfFolderView::onSectionClicked);
  horizontalHeader()->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(horizontalHeader(), &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
    QMenu *menu = createColumnMenu();
    menu->exec(horizontalHeader()->mapToGlobal(pos));
    delete menu;
  });
  connect(horizontalHeader(), &QHeaderView::sectionResized, this,
          [this](int section, int, int width) { saveColumnWidth(section, width); });
  connect(horizontalHeader(), &QHeaderView::sectionMoved, this, [this] { arrangeColumns(); });
  horizontalHeader()->viewport()->installEventFilter(this);
  // Rows are one height, as upstream's list's: the row header Details shows
  // resizes none, and the band counts rows by that height (bandRows).
  verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
  connect(this, &QTableView::doubleClicked, this, &ZpfFolderView::onRowDoubleClicked);
}

void ZpfFolderView::loadOptions(const ZpfEngineLink *link) {
  if (!link || !ZPF_HAS(link, settings_get))
    return;
  // The panels' preferences in one read (zpf_panel_options): the model's,
  // which says in the status line when one cannot be read.
  ZpfPanelOptions options = zpfPanelDefaults();
  const char *failed = nullptr;
  if (model_) {
    model_->loadDisplayOptions();
    options = model_->panelOptions();
  } else
    zpf_panel_options(ZPF_CALL(link, settings_get), &options, &failed);
  setShowGrid(options.show_grid != 0);
  singleClick_ = options.single_click != 0;
  alternativeSelection_ = options.alternative != 0;
  setProperty("fullRow", options.full_row != 0);
  viewport()->update();
  emit optionsLoaded();
}

#include "file_clipboard.h"
void ZpfFolderView::setFolderModel(ZpfFolderModel *model) {
  delete ZpfFileClipboard::forView(this);
  if (model)
    new ZpfFileClipboard(this, model, model->engineLink());
  if (model_)
    disconnect(model_, nullptr, this, nullptr);
  if (selectionModel())
    disconnect(selectionModel(), nullptr, this, nullptr);
  setModel(model);
  model_ = model;
  mode_labels_measured_ = false;
  if (selectionModel()) {
    connect(selectionModel(), &QItemSelectionModel::selectionChanged, this, &ZpfFolderView::syncSelFromCore);
    connect(selectionModel(), &QItemSelectionModel::currentChanged, this, &ZpfFolderView::syncSelFromCore);
  }
  if (model_) {
    // A change made elsewhere (a menu command, a listing) is shown and
    // announced here; one the view asks for, once the view's request is done
    // (asking_), so each change is announced once.
    connect(model_, &ZpfFolderModel::selectionChanged, this, [this]() {
      if (asking_)
        return;
      syncSelFromCore();
      emit selectionSynced();
    });
    // Bind before open too: a later open must install its profile and navigation wiring.
    connect(model_, &ZpfFolderModel::folderChanged, this, [this]() {
      refreshProfile();
      syncSelFromCore(); /* new folder = fresh tri-state: the projection follows */
      emit folderNavigated();
    });
    connect(model_, &ZpfFolderModel::sortChanged, this, &ZpfFolderView::syncSortIndicator);
    // A resort arrives as a layout change: rows moved, item-keyed state did not.
    // Re-project so the Qt-side highlight lands on the items' new rows.
    connect(model_, &QAbstractItemModel::layoutChanged, this, &ZpfFolderView::syncSelFromCore);
    connect(model_, &QAbstractItemModel::modelReset, this, &ZpfFolderView::syncSelFromCore);
    // A listing ends a band being dragged: its folder is another.
    connect(model_, &QAbstractItemModel::modelReset, this, &ZpfFolderView::endBand);
    const auto relisted = [this] {
      nameTimer_.stop();
      endNameEdit(false);
    };
    connect(model_, &QAbstractItemModel::modelAboutToBeReset, this, relisted);
    connect(model_, &QAbstractItemModel::layoutAboutToBeChanged, this, relisted);
    // The names List and the icon modes lay out by are measured again once
    // the rows or their names change, in the pass that follows
    // (updateGeometries), not in every pass.
    const auto namesChanged = [this] {
      mode_labels_measured_ = false;
      if (!detailsLayout())
        scheduleDelayedItemsLayout();
    };
    connect(model_, &QAbstractItemModel::modelReset, this, namesChanged);
    connect(model_, &QAbstractItemModel::dataChanged, this,
            [namesChanged](const QModelIndex &, const QModelIndex &, const QList<int> &roles) {
              if (roles.isEmpty() || roles.contains(Qt::DisplayRole))
                namesChanged();
            });
    connect(model_, &QObject::destroyed, this, [this]() {
      model_ = nullptr;
      refreshProfile();
    });
  }
  refreshProfile();
}

void ZpfFolderView::refreshProfile() {
  syncing_columns_ = true;
  const bool ready = model_ && model_->columnTable();
  if (ready)
    loadColumnProfile();
  else
    column_state_.clear();
  horizontalHeader()->setSortIndicatorShown(ready);
  if (ready) {
    for (int section = 0; section < model_->columnCount(); section++) {
      setColumnWidth(section, zpf_column_width(model_->columnAt(section)));
    }
    applyHeaderOrder();
  }
  setEnabled(ready && model_->selAvailable());
  setToolTip(ready && !model_->selAvailable() ? zpfTr("Operation is not supported.") : QString());
  syncSortIndicator();
  syncing_columns_ = false;
  updateGeometries();
}

/* ---- navigation: requests to the model, named refusals, no path arithmetic ---- */

void ZpfFolderView::navigateUp() {
  if (!model_) {
    return;
  }
  QString error;
  const QString parent = model_->parentPath();
  if (!model_->goUp(&error)) {
    fprintf(stderr, "zpf-view nav refused: %s\n", model_->lastError().toUtf8().constData());
    if (!parent.isEmpty() && model_->navigationResult() != ZPFM_ERR_ABORTED && !error.isEmpty())
      zpfWarning(this, QStringLiteral("7zpfm"), error);
  }
}

bool ZpfFolderView::enterRowAt(int row) {
  // "..", focused and selected, goes up, as upstream's OpenSelectedItems;
  // focused alone, the operated items open.
  if (model_ && model_->parentRow(row) && model_->parentSelected()) {
    navigateUp();
    return true;
  }
  if (openRow)
    return openRow(row);
  if (!model_) {
    return false;
  }
  QString error;
  if (!model_->enterRow(row, &error)) {
    fprintf(stderr, "zpf-view nav refused: %s\n", model_->lastError().toUtf8().constData());
    return false;
  }
  return true;
}

void ZpfFolderView::enterCurrent() {
  const QModelIndex current =
      model_ && model_->selAvailable() ? model_->index(model_->focusRow(), 0) : QModelIndex();
  if (!current.isValid()) {
    fprintf(stderr, "zpf-view nav refused: no-current-row (Enter needs a cursor row)\n");
    return;
  }
  enterRowAt(current.row());
}

bool ZpfFolderView::focusNextPrevChild(bool next) {
  if (!tabPressed)
    return QTableView::focusNextPrevChild(next);
  tabPressed();
  return true;
}

QKeySequence zpfHintKey(const QString &hint) {
  if (hint.contains("Grey")) {
    int key = hint.contains('*') ? Qt::Key_Asterisk : !hint.contains('-') ? Qt::Key_Plus : Qt::Key_Minus;
    int mods = Qt::KeypadModifier;
    if (hint.startsWith("Shift"))
      mods |= Qt::ShiftModifier;
    if (hint.startsWith("Alt"))
      mods |= Qt::AltModifier;
    return QKeySequence(key | mods);
  }
  QString value = hint;
  value.replace("Enter", "Return");
  value.replace("PgDn", "PgDown");
  return QKeySequence::fromString(value, QKeySequence::PortableText);
}
QKeySequence zpfCommandKey(const char *symbol) {
  ZpfKeyRow row{};
  for (int64_t i = 0; i < zpf_key_layout_count(); ++i)
    if (zpf_key_layout_row(i, &row) == ZPFM_OK && *row.key && !std::strcmp(row.symbol, symbol))
      return zpfHintKey(QString::fromUtf8(row.key));
  return QKeySequence();
}
Qt::KeyboardModifiers zpfKeyModifiers(const char *words) {
  const QString text = QString::fromUtf8(words);
  Qt::KeyboardModifiers modifiers;
  if (text.contains("Shift"))
    modifiers |= Qt::ShiftModifier;
  if (text.contains("Ctrl"))
    modifiers |= Qt::ControlModifier;
  if (text.contains("Alt"))
    modifiers |= Qt::AltModifier;
  return modifiers;
}
int zpfKeyRow(const QKeyEvent *key, ZpfKeyRow *row) {
  const auto mods = key->modifiers() & ~Qt::KeypadModifier;
  const int code = key->key() == Qt::Key_Enter     ? Qt::Key_Return
                   : key->key() == Qt::Key_Backtab ? Qt::Key_Tab
                                                   : key->key();
  // A row's key exactly first; then a row's key held with modifiers the row
  // allows too.
  for (const bool exact : {true, false})
    for (int64_t i = 0; i < zpf_key_layout_count(); ++i) {
      if (zpf_key_layout_row(i, row) != ZPFM_OK || !*row->key)
        continue;
      const QString text = QString::fromUtf8(row->key);
      // A character ("\\" and "/"): as it is typed, on the main keyboard or
      // the numpad.
      if (text.size() == 1) {
        if (exact && key->text() == text &&
            !(mods & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)))
          return 1;
        continue;
      }
      const QKeySequence wanted = zpfHintKey(text);
      if (wanted.isEmpty() || wanted[0].key() != code)
        continue;
      // A Grey key is the numpad's; any other is either keyboard's.
      const auto own = wanted[0].keyboardModifiers();
      const auto pressed = (own & Qt::KeypadModifier) ? key->modifiers() : mods;
      if (exact && pressed == own)
        return 1;
      if (!exact && (pressed & own) == own && !(pressed & ~own & ~zpfKeyModifiers(row->also)))
        return 2;
    }
  return 0;
}

void ZpfFolderView::keyPressEvent(QKeyEvent *event) {
  nameTimer_.stop();
  /* The list's keys of the core's table (zpf_key_layout_row): Backspace and
   * Ctrl+PgUp go up (upstream's CMyListView), Alt with Up, Left or Right
   * opens a folder in the other panel, Enter opens the cursor row, Tab with
   * Ctrl (Tab alone moves the focus: focusNextPrevChild) the other panel.
   * They are consumed, never passed to editing. */
  ZpfKeyRow row{};
  const QString symbol = zpfKeyRow(event, &row) ? QString::fromUtf8(row.symbol) : QString();
  if (symbol == "IDM_OPEN_PARENT_FOLDER") {
    navigateUp();
    return;
  }
  if (symbol == "ZPF_SAME_FOLDER" || symbol == "ZPF_SUB_FOLDER") {
    if (otherPanelPressed)
      otherPanelPressed(symbol == "ZPF_SUB_FOLDER");
    return;
  }
  if (symbol == "IDM_OPEN") {
    enterCurrent();
    return;
  }
  if (symbol == "ZPF_SWITCH_PANEL" && tabPressed) {
    tabPressed();
    return;
  }
  /* With a selection-capable engine every row-movements key is a request to
   * the seam, not to QTableView's own selection machinery. Without the caps bit the
   * listing is visibly disabled (see folder_view.h). */
  if (model_ && model_->selAvailable() && handleSelKey(event)) {
    return;
  }
  event->ignore(); // Unmapped keys cannot mutate Qt selection/focus behind the core.
}

bool ZpfFolderView::handleSelKey(QKeyEvent *event) {
  ZpfKeyRow row{};
  if (zpfKeyRow(event, &row) && !std::strcmp(row.symbol, "IDM_SELECT_ALL")) {
    const QScopedValueRollback<bool> asking(asking_, true);
    QString err;
    if (!model_->selApply(ZPFM_SEL_OP_SELECT_ALL, ZPFM_TRUE, &err)) {
      fprintf(stderr, "zpf-view sel refused: %s\n", err.toUtf8().constData());
    }
    syncSelFromCore();
    emit selectionSynced();
    return true;
  }
  // Shift itself going down ends alternative selection mode's run
  // (upstream's VK_SHIFT); the key stays no one's.
  if (event->key() == Qt::Key_Shift && alternativeSelection_) {
    ZpfListGeometry none{};
    none.struct_size = sizeof none;
    int64_t show = -1;
    model_->displayKey(ZPF_KEY_SHIFT_PRESSED, 0, none, &show);
    return false;
  }
  int64_t key = 0;
  switch (event->key()) {
  case Qt::Key_Up:
    key = ZPF_KEY_UP;
    break;
  case Qt::Key_Down:
    key = ZPF_KEY_DOWN;
    break;
  case Qt::Key_Left:
    key = ZPF_KEY_LEFT;
    break;
  case Qt::Key_Right:
    key = ZPF_KEY_RIGHT;
    break;
  case Qt::Key_Home:
    key = ZPF_KEY_HOME;
    break;
  case Qt::Key_End:
    key = ZPF_KEY_END;
    break;
  case Qt::Key_PageUp:
    key = ZPF_KEY_PAGE_UP;
    break;
  case Qt::Key_PageDown:
    key = ZPF_KEY_PAGE_DOWN;
    break;
  case Qt::Key_Space:
    key = ZPF_KEY_SPACE;
    break;
  case Qt::Key_Insert:
    key = ZPF_KEY_INSERT;
    break;
  default:
    return false;
  }
  const int64_t modifiers = ((event->modifiers() & Qt::ShiftModifier) ? ZPF_KEY_SHIFT : 0) |
                            ((event->modifiers() & Qt::ControlModifier) ? ZPF_KEY_CTRL : 0) |
                            ((event->modifiers() & Qt::AltModifier) ? ZPF_KEY_ALT : 0);
  // What the view shows (zpf_display_key): in Details the fully visible rows,
  // in the other modes a page and the rows per line or column.
  ZpfListGeometry geometry{};
  geometry.struct_size = sizeof geometry;
  geometry.mode = mode_;
  geometry.stride = detailsLayout() ? 1 : modeStride();
  geometry.rtl = isRightToLeft() ? 1 : 0;
  geometry.alternative = alternativeSelection_ ? 1 : 0;
  if (detailsLayout()) {
    geometry.first = qMax(0, rowAt(0));
    int last = rowAt(viewport()->height() - 1);
    if (last < 0)
      last = model_->rowCount(QModelIndex()) - 1;
    if (last > geometry.first && rowViewportPosition(last) + rowHeight(last) > viewport()->height())
      --last;
    geometry.last = last;
  } else
    geometry.page = mode_ == List ? qMax(1, viewport()->width() / modeCellSize().width()) * geometry.stride
                                  : qMax(1, viewport()->height() / modeCellSize().height()) * geometry.stride;
  int64_t show = -1;
  // In Tree view Right and Left expand and collapse, go in and up
  // (zpf_tree_key), listing a folder as an expansion does.
  const bool treeKey = model_->treeShown() && (key == ZPF_KEY_LEFT || key == ZPF_KEY_RIGHT);
  const int64_t focus = model_->selFocus();
  // The folder's name, which its window and a failure say: one that cannot
  // be read or shown stops the key, said where a folder that cannot be listed is.
  int64_t named = ZPFM_OK;
  const QString focusItemName = treeKey && focus >= 0 ? model_->itemName(focus, &named) : QString();
  const QString focusName =
      treeKey && focus >= 0 && named == ZPFM_OK ? model_->shownName(focusItemName, &named) : QString();
  const QScopedValueRollback<bool> asking(asking_, true);
  if (named != ZPFM_OK)
    zpfWarning(this, zpfTr("Tree View"), zpfEngineError(named));
  const int64_t r = named != ZPFM_OK ? named
                    : treeKey
                        ? runTree(focusName,
                                  [&](int64_t (*cancel)(void *), void *opaque) {
                                    return model_->treeKey(key, modifiers, geometry, &show, cancel, opaque);
                                  })
                        : model_->displayKey(key, modifiers, geometry, &show);
  // Ctrl+Insert and Shift+Insert are Copy and Paste (the Edit menu's
  // shortcuts), as upstream; they never change the selection.
  if (r == ZPFM_ERR_NOT_SUPPORTED)
    return key == ZPF_KEY_INSERT;
  if (r != ZPFM_OK && !treeKey)
    fprintf(stderr, "zpf-view sel refused: %s\n", zpfEngineError(r).toUtf8().constData());
  syncSelFromCore();
  emit selectionSynced();
  // The focus row into view, without letting Qt pick a different current.
  if (show >= 0)
    scrollTo(model_->index(int(show), 0));
  return true;
}

bool ZpfFolderView::onItemAt(const QPoint &point) const {
  const QModelIndex idx = indexAt(point);
  return idx.isValid() && (!detailsLayout() || idx.column() == 0 || property("fullRow").toBool());
}

void ZpfFolderView::mousePressEvent(QMouseEvent *event) {
  // Tree view: a press on a folder's indicator expands or collapses it, with
  // Alt everything below it (Expand All, Collapse All), and selects nothing.
  if (event->button() == Qt::LeftButton && model_ && model_->selAvailable()) {
    const int row = treeIndicatorAt(event->pos());
    if (row >= 0) {
      endBand();
      pressedRow_ = -1;
      const bool expanded =
          model_->data(model_->index(row, 0), ZpfFolderModel::TreeFlagsRole).toInt() & int(ZPF_TREE_EXPANDED);
      changeTree(row, !expanded, (event->modifiers() & Qt::AltModifier) != 0);
      event->accept();
      return;
    }
  }
  nameTimer_.stop();
  // A press on the one item selected, focused in a list that had the focus
  // before it (which the press itself gives): its release may edit the name.
  const QModelIndex named = indexAt(event->pos());
  nameClick_ = event->button() == Qt::LeftButton && event->modifiers() == Qt::NoModifier && !singleClick_ &&
               model_ && model_->selAvailable() && named.isValid() && named.column() == 0 &&
               focused_.isValid() && focused_.elapsed() > QApplication::doubleClickInterval() &&
               named.data(ZpfFolderModel::SelFocusRole).toBool() &&
               named.data(ZpfFolderModel::SelOsRole).toBool() && model_->selCount(ZPFM_SEL_OS) == 1 &&
               nameRect(named).contains(event->pos());
  pressPosition_ = event->pos();
  pressedRow_ = event->button() == Qt::LeftButton && event->modifiers() == Qt::NoModifier
                    ? indexAt(event->pos()).row()
                    : -1;
  endBand();
  /* With selection live, EVERY left press is consumed here and is the core's
   * (zpf_display_press): on a row a click, Shift a range, Ctrl a toggle; on
   * blank space, and with Full row select off a cell outside Name, a press
   * that deselects all, as upstream's list. QTableView's own press handling —
   * rubber bands, current-index moves, word-wise selection — is unreachable,
   * which is the whole point of the core-owned selection. A right press is
   * the core's too (zpf_display_right_press), so that the context menu and a
   * right drag act on the item under the pointer. */
  const bool right = event->button() == Qt::RightButton;
  if ((right || event->button() == Qt::LeftButton) && model_ && model_->selAvailable()) {
    const QModelIndex idx = indexAt(event->pos());
    const bool onItem = onItemAt(event->pos());
    if (!onItem)
      pressedRow_ = -1;
    const int64_t modifiers = ((event->modifiers() & Qt::ShiftModifier) ? ZPF_KEY_SHIFT : 0) |
                              ((event->modifiers() & Qt::ControlModifier) ? ZPF_KEY_CTRL : 0);
    const QScopedValueRollback<bool> asking(asking_, true);
    const int64_t row = onItem ? idx.row() : -1;
    const int64_t r = right ? model_->displayRightPress(row, alternativeSelection_)
                            : model_->displayPress(row, modifiers, alternativeSelection_);
    if (r != ZPFM_OK)
      fprintf(stderr, "zpf-view sel refused: %s\n", zpfEngineError(r).toUtf8().constData());
    syncSelFromCore();
    emit selectionSynced();
    // Off an item a drag selects a group of rows, as upstream's list view
    // (none in alternative selection mode, a single-selection list).
    if (!right && !onItem && !alternativeSelection_ && model_->rowCount() > 0) {
      bandArmed_ = true;
      bandOrigin_ = contentPos(event->pos());
      bandModifiers_ = modifiers;
    }
    return;
  }
  event->ignore(); // No native selection mutation.
}

// A point of the viewport in the list's content: the band keeps its origin
// there as the list scrolls.
QPoint ZpfFolderView::contentPos(const QPoint &point) const {
  // Details keeps the viewport's x (mirrored as the header is) and the rows'
  // y; the other modes their cells' logical place.
  if (detailsLayout())
    return point + QPoint(horizontalHeader()->offset(), verticalHeader()->offset());
  return QStyle::visualPos(layoutDirection(), viewport()->rect(), point) +
         QPoint(horizontalScrollBar()->value(), verticalScrollBar()->value());
}

// The display rows a band covers (content coordinates): in Details those
// whose Name cell it touches, as the list view's items are their labels with
// Full row select off; in the other modes the cells it touches.
std::vector<int64_t> ZpfFolderView::bandRows(const QRect &content) const {
  std::vector<int64_t> rows;
  const int count = model_ ? model_->rowCount() : 0;
  if (count == 0)
    return rows;
  if (detailsLayout()) {
    // The Name column wherever it is shown; with Full row select on, whole
    // rows. In the viewport's x, as the header shows the columns.
    int name = 0;
    for (int c = 0; c < model_->columnCount(); ++c)
      if (const ZpfColumn *column = model_->columnAt(c); column && (column->flags & ZPF_COL_FLAG_NAME))
        name = c;
    const int left = columnViewportPosition(name), width = columnWidth(name);
    // Every row's height (fixed in the constructor).
    const int height = qMax(1, verticalHeader()->defaultSectionSize());
    const int x0 = content.left() - horizontalHeader()->offset(),
              x1 = content.right() - horizontalHeader()->offset();
    if ((!property("fullRow").toBool() && (x1 < left || x0 >= left + width)) || content.bottom() < 0)
      return rows;
    for (int row = qMax(0, content.top() / height); row <= qMin(count - 1, content.bottom() / height); ++row)
      rows.push_back(row);
    return rows;
  }
  const QSize cell = modeCellSize();
  const int stride = modeStride();
  for (int x = qMax(0, content.left() / cell.width()); x <= content.right() / cell.width(); ++x)
    for (int y = qMax(0, content.top() / cell.height()); y <= content.bottom() / cell.height(); ++y) {
      if ((mode_ == List ? y : x) >= stride)
        continue;
      const int row = mode_ == List ? x * stride + y : y * stride + x;
      if (row < count)
        rows.push_back(row);
    }
  return rows;
}

void ZpfFolderView::moveBand(const QPoint &point) {
  bandLast_ = point;
  const QRect content = QRect(bandOrigin_, contentPos(point)).normalized();
  // A band the core refuses ends, said in the status line as GTK's; out of
  // memory too, as the core's copies are the listing's size: 7zpfm goes on.
  const auto failed = [this](int64_t r) {
    endBand();
    emit statusFailed(zpfFrontendText(ZPF_FRONTEND_TEXT_MOVE_FOCUS, zpfEngineError(r)));
  };
  if (!banding_) {
    if (const int64_t r = model_->displayBand(ZPF_BAND_BEGIN, {}, bandModifiers_); r != ZPFM_OK)
      return failed(r);
    banding_ = true;
    if (!band_)
      band_ = new QRubberBand(QRubberBand::Rectangle, viewport());
    if (!bandScroll_) {
      // Past the list's edge it scrolls, as the list view does.
      bandScroll_ = new QTimer(this);
      bandScroll_->setInterval(50);
      connect(bandScroll_, &QTimer::timeout, this, [this] {
        if (!banding_)
          return;
        const QRect area = viewport()->rect();
        QScrollBar *bar = mode_ == List ? horizontalScrollBar() : verticalScrollBar();
        // From the leading edge, as List's scroll bar counts (contentPos).
        const QPoint logical = QStyle::visualPos(layoutDirection(), area, bandLast_);
        const int at = mode_ == List ? logical.x() : logical.y();
        const int end = mode_ == List ? area.right() : area.bottom();
        const int step = at < 0 ? -1 : at > end ? 1 : 0;
        if (step && bar->value() + step >= bar->minimum() && bar->value() + step <= bar->maximum()) {
          bar->setValue(bar->value() + step * qMax(1, bar->singleStep()));
          moveBand(bandLast_);
        }
      });
    }
    band_->show();
    bandScroll_->start();
  }
  const QScopedValueRollback<bool> asking(asking_, true);
  const int64_t r = model_->displayBand(ZPF_BAND_MOVE, bandRows(content), bandModifiers_);
  if (r == ZPFM_ERR_INVALID_ARG) {
    // The folder was listed again (Auto Refresh): the band ends there.
    endBand();
    return;
  }
  if (r != ZPFM_OK)
    return failed(r);
  // Shown in the viewport's coordinates.
  QRect shown;
  if (detailsLayout()) {
    shown = content.translated(-QPoint(horizontalHeader()->offset(), verticalHeader()->offset()));
  } else {
    shown = content.translated(-QPoint(horizontalScrollBar()->value(), verticalScrollBar()->value()));
    shown = QStyle::visualRect(layoutDirection(), viewport()->rect(), shown);
  }
  band_->setGeometry(shown);
  syncSelFromCore();
  emit selectionSynced();
}

void ZpfFolderView::endBand() {
  bandArmed_ = false;
  if (!banding_)
    return;
  banding_ = false;
  if (model_)
    model_->displayBand(ZPF_BAND_END, {}, 0);
  if (band_)
    band_->hide();
  if (bandScroll_)
    bandScroll_->stop();
}

void ZpfFolderView::focusInEvent(QFocusEvent *event) {
  focused_.start();
  QTableView::focusInEvent(event);
}

// A band whose release never came (a popup took the mouse) ends with the focus.
void ZpfFolderView::focusOutEvent(QFocusEvent *event) {
  endBand();
  nameTimer_.stop();
  focused_.invalidate();
  QTableView::focusOutEvent(event);
}

void ZpfFolderView::hideEvent(QHideEvent *event) {
  endBand();
  QTableView::hideEvent(event);
}

void ZpfFolderView::mouseMoveEvent(QMouseEvent *event) {
  if (bandArmed_ && model_ && (event->buttons() & Qt::LeftButton)) {
    if (banding_ || (event->pos() - pressPosition_).manhattanLength() >= QApplication::startDragDistance())
      moveBand(event->pos());
    return;
  }
  QTableView::mouseMoveEvent(event);
}

void ZpfFolderView::mouseReleaseEvent(QMouseEvent *event) {
  if (bandArmed_ || banding_) {
    endBand();
    pressedRow_ = -1;
    return;
  }
  const int row = pressedRow_;
  pressedRow_ = -1;
  if (nameClick_ && (event->pos() - pressPosition_).manhattanLength() < 4)
    nameTimer_.start(QApplication::doubleClickInterval());
  nameClick_ = false;
  if (singleClick_ && event->button() == Qt::LeftButton && event->modifiers() == Qt::NoModifier && row >= 0 &&
      indexAt(event->pos()).row() == row && (event->pos() - pressPosition_).manhattanLength() < 4) {
    enterRowAt(row);
    return;
  }
  QTableView::mouseReleaseEvent(event);
}

void ZpfFolderView::mouseDoubleClickEvent(QMouseEvent *event) {
  nameTimer_.stop();
  nameClick_ = false;
  // A tree indicator's second press opens nothing and changes nothing more,
  // as a tree's (its first press changed it).
  if (event->button() == Qt::LeftButton && treeIndicatorAt(event->pos()) >= 0) {
    pressedRow_ = -1;
    event->accept();
    return;
  }
  if (singleClick_) {
    pressedRow_ = -1;
    event->accept();
    return;
  }
  if (event->button() == Qt::LeftButton && model_ && model_->selAvailable()) {
    const QModelIndex idx = indexAt(event->pos());
    if (idx.isValid() && (idx.column() == 0 || property("fullRow").toBool())) {
      enterRowAt(idx.row()); /* the paired first press already did the CLICK */
    }
    return;
  }
  QTableView::mouseDoubleClickEvent(event);
}

void ZpfFolderView::selectAll() {
  if (model_ && model_->selAvailable()) {
    const QScopedValueRollback<bool> asking(asking_, true);
    QString err;
    if (!model_->selApply(ZPFM_SEL_OP_SELECT_ALL, ZPFM_TRUE, &err)) {
      fprintf(stderr, "zpf-view sel refused: %s\n", err.toUtf8().constData());
    }
    syncSelFromCore();
    emit selectionSynced();
    return;
  }
  fprintf(stderr, "zpf-view sel refused: ZPFM_CAP_SELECTION\n");
}

void ZpfFolderView::clearSelection() {
  if (model_ && model_->selAvailable()) {
    const QScopedValueRollback<bool> asking(asking_, true);
    QString err;
    if (!model_->selApply(ZPFM_SEL_OP_SELECT_ALL, ZPFM_FALSE, &err)) {
      fprintf(stderr, "zpf-view sel refused: %s\n", err.toUtf8().constData());
    }
    syncSelFromCore();
    emit selectionSynced();
    return;
  }
  fprintf(stderr, "zpf-view sel refused: ZPFM_CAP_SELECTION\n");
}

void ZpfFolderView::syncSelFromCore() {
  QItemSelectionModel *sm = selectionModel();
  if (!model_ || !sm || syncing_sel_) {
    return;
  }
  syncing_sel_ = true;
  /* One-way projection: build the Qt selection from the seam's OS set (row-wise,
   * whole objects), then park the current index on the focus row. Nothing here
   * writes back; if the seam refuses, the projection is empty, which is the truth. */
  QItemSelection projected;
  const int cols = model_->columnCount(QModelIndex());
  const int rows = cols > 0 ? model_->rowCount() : 0;
  auto shown = [&](int row) {
    return model_->rowSelected(row);
  };
  // One range per run of selected rows, not one per row.
  for (int row = 0; row < rows;) {
    if (!shown(row)) {
      ++row;
      continue;
    }
    const int first = row;
    while (row < rows && shown(row))
      ++row;
    projected.select(model_->index(first, 0), model_->index(row - 1, cols - 1));
  }
  sm->clearSelection();
  if (!projected.isEmpty()) {
    sm->select(projected, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  }
  const int frow = model_->focusRow();
  /* The current index (focus rect) is the seam's focus row — moved via the
   * selection model's NoUpdate command so it cannot touch the selection set. */
  sm->setCurrentIndex(frow >= 0 ? model_->index(frow, 0) : QModelIndex(), QItemSelectionModel::NoUpdate);
  syncing_sel_ = false;
  if (!detailsLayout())
    viewport()->update();
}

void ZpfFolderView::onRowDoubleClicked(const QModelIndex &index) {
  if (index.isValid()) {
    enterRowAt(index.row());
  }
}

void ZpfFolderView::onSectionClicked(int section) {
  QString error;
  // A sort the model refuses is said in the status line, as Swift's.
  if (model_ && !model_->resortDefault(section, &error))
    emit statusFailed(zpfFrontendText(ZPF_FRONTEND_TEXT_SORT, error));
  syncSortIndicator(); /* success or refusal: the indicator tells the engine's truth */
}

void ZpfFolderView::syncSortIndicator() {
  QHeaderView *header = horizontalHeader();
  if (!model_) {
    header->setSortIndicator(-1, Qt::AscendingOrder);
    return;
  }
  const int column = model_->sortIndicatorColumn();
  if (column < 0) {
    header->setSortIndicator(-1, Qt::AscendingOrder); /* no column, no claim */
  } else {
    header->setSortIndicator(column, model_->sortIndicatorOrder());
  }
}

/* ---- Tree view (zpfm_tree.h): the indicator, changes and their progress ---- */

int ZpfFolderView::treeProgressDelay = int(ZPF_WAIT_WINDOW_MS);

int ZpfFolderView::treeIndicatorAt(const QPoint &point) const {
  if (!model_ || !model_->treeShown() || mode_ != Tree)
    return -1;
  const QModelIndex idx = indexAt(point);
  if (!idx.isValid() || idx.column() != 0)
    return -1;
  const int flags = model_->data(idx, ZpfFolderModel::TreeFlagsRole).toInt();
  if (!(flags & int(ZPF_TREE_EXPANDABLE)))
    return -1;
  // The indicator's place in the Name cell: its depth's indentation, from
  // the cell's leading edge (ZpfRowDelegate draws it there).
  const int depth = model_->data(idx, ZpfFolderModel::TreeDepthRole).toInt();
  const int indent = ZpfRowDelegate::treeIndentation(this);
  const QRect cell = visualRect(idx);
  const int from = isRightToLeft() ? cell.right() - point.x() : point.x() - cell.left();
  return from >= depth * indent && from < (depth + 1) * indent ? idx.row() : -1;
}

int64_t ZpfFolderView::runTree(const QString &name,
                               const std::function<int64_t(int64_t (*)(void *), void *)> &run) {
  // A change that lists folders shows its progress after a moment, as View's
  // folder totals, and its Cancel stops it. Nothing else runs until the window
  // shows: no other panel lists a folder in the middle of the change.
  QProgressDialog progress(QString(), zpfTr("Cancel"), 0, 0, this);
  progress.setObjectName("ZpfTreeProgress");
  // The folder's name is untrusted: plain text, shortened in its middle.
  auto *label = new QLabel(&progress);
  label->setTextFormat(Qt::PlainText);
  label->setText(label->fontMetrics().elidedText(name, Qt::ElideMiddle, 400));
  progress.setLabel(label);
  zpfSetWindowTitle(&progress, zpfTr("Tree View"));
  progress.setWindowModality(Qt::ApplicationModal);
  struct Shown {
    QProgressDialog &window;
    QElapsedTimer started, ran;
  } shown{progress, {}, {}};
  shown.started.start();
  const auto cancel = [](void *opaque) -> int64_t {
    auto &at = *static_cast<Shown *>(opaque);
    if (!at.window.isVisible()) {
      if (at.started.elapsed() < treeProgressDelay)
        return 0;
      at.window.show();
    }
    // Its events every 50 ms: the core asks between entries.
    if (!at.ran.isValid() || at.ran.elapsed() >= 50) {
      QApplication::processEvents();
      at.ran.start();
    }
    return at.window.wasCanceled() ? 1 : 0;
  };
  const int64_t r = run(cancel, &shown);
  progress.reset();
  progress.hide();
  // The folder that could not be listed, with its reason, as an open says it.
  if (r != ZPFM_OK && r != ZPFM_ERR_ABORTED && r != ZPFM_ERR_NOT_SUPPORTED)
    zpfWarning(this, zpfTr("Tree View"), zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, name, zpfEngineError(r)));
  return r;
}

bool ZpfFolderView::changeTree(int row, bool expand, bool all) {
  const int64_t item = model_ ? model_->itemIndexAt(row) : -1;
  if (item < 0)
    return false;
  // The folder's name, which its window and a failure say: one that cannot
  // be read or shown changes nothing, said where a folder that cannot be listed is.
  int64_t named = ZPFM_OK;
  const QString itemName = model_->itemName(item, &named);
  const QString name = named == ZPFM_OK ? model_->shownName(itemName, &named) : QString();
  if (named != ZPFM_OK) {
    zpfWarning(this, zpfTr("Tree View"), zpfEngineError(named));
    return false;
  }
  const QScopedValueRollback<bool> asking(asking_, true);
  const int64_t r = runTree(name, [&](int64_t (*cancel)(void *), void *opaque) {
    return model_->treeChange(item, expand, all, cancel, opaque);
  });
  syncSelFromCore();
  emit selectionSynced();
  const int focus = model_->focusRow();
  if (focus >= 0)
    scrollTo(model_->index(focus, 0));
  return r == ZPFM_OK;
}
