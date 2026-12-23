#include "localisation.h"
#include "engine_error.h"
// Header popup and a one-way projection of the core's persisted column records.
#include "folder_view.h"
#include "folder_model.h"
#include <QHeaderView>
#include <QMenu>
#include <QApplication>
#include <QEventLoop>
#include <QScopedValueRollback>
#include <QTimer>
#include <algorithm>
#include <cstdio>

void ZpfFolderView::columnFailure(int64_t result) {
  column_error_ = zpfFrontendText(ZPF_FRONTEND_TEXT_COLUMNS_FAILED, zpfEngineError(result));
  horizontalHeader()->setToolTip(column_error_);
  fprintf(stderr, "zpf-columns: %s\n", column_error_.toUtf8().constData());
  emit statusFailed(column_error_);
}
void ZpfFolderView::loadColumnProfile() {
  column_error_.clear();
  horizontalHeader()->setToolTip(QString());
  const auto *catalog = model_->columnCatalog();
  if (!catalog) {
    column_state_.clear();
    return;
  }
  // The columns are read before anything shown changes. One that cannot be
  // read keeps the columns shown, the failure said (the view's read fails
  // only for memory, which ends 7zpfm: ZpfFolderModel::viewColumns).
  QVector<ZpfmColumnState> stored;
  const int64_t r = model_->loadColumns(&stored);
  const bool failed = r != ZPFM_OK && r != ZPFM_ERR_NOT_SUPPORTED;
  if (failed) {
    columnFailure(r);
    stored.clear();
    for (int c = 0; c < model_->columnCount(); ++c)
      stored.append({zpf_column_id(model_->columnAt(c)), 1, model_->columnAt(c)->width});
  }
  column_state_.clear();
  // Ignore unknown ids from another schema; retain defaults for newly introduced ids.
  for (const auto &record : stored)
    for (int i = 0; i < catalog->count; ++i)
      if (zpf_column_id(&catalog->cols[i]) == record.id) {
        column_state_.append(record);
        break;
      }
  for (int i = 0; i < catalog->count; ++i) {
    const auto &c = catalog->cols[i];
    const auto id = zpf_column_id(&c);
    bool found = false;
    for (const auto &record : column_state_)
      if (record.id == id)
        found = true;
    if (found)
      continue;
    bool visible = false;
    const auto *defaults = model_->columnTable();
    for (int j = 0; !failed && j < defaults->count; ++j)
      if (zpf_column_id(&defaults->cols[j]) == id)
        visible = true;
    column_state_.append({id, visible ? 1 : 0, zpf_column_width(&c)});
  }
  model_->projectColumns(column_state_);
  if (!model_->columnsAvailable())
    horizontalHeader()->setToolTip(zpfTr("Operation is not supported."));
}
// The order the columns are shown in. The model keeps Name first, as
// upstream's list keeps its columns (ItemProperty_Compare_NameFirst); the
// state's order is the header's, every earlier move put right first, as
// upstream's SetColumnOrderArray shows the saved order.
void ZpfFolderView::applyHeaderOrder() {
  if (!model_)
    return;
  QScopedValueRollback<bool> guard(syncing_columns_, true);
  auto *header = horizontalHeader();
  int visual = 0;
  for (const auto &record : column_state_) {
    if (!record.visible)
      continue;
    int logical = -1;
    for (int c = 0; c < model_->columnCount() && logical < 0; ++c)
      if (const auto *column = model_->columnAt(c); column && zpf_column_id(column) == record.id)
        logical = c;
    if (logical < 0)
      continue;
    if (header->visualIndex(logical) != visual)
      header->moveSection(header->visualIndex(logical), visual);
    ++visual;
  }
}
void ZpfFolderView::applyColumnProfile() {
  QScopedValueRollback<bool> guard(syncing_columns_, true);
  model_->projectColumns(column_state_);
  for (int i = 0; i < model_->columnCount(); ++i)
    setColumnWidth(i, model_->columnAt(i)->width);
  applyHeaderOrder();
  syncSortIndicator();
  syncSelFromCore();
  updateGeometries();
}
QMenu *ZpfFolderView::createColumnMenu() {
  auto *menu = new QMenu(this);
  menu->setObjectName(QStringLiteral("columnVisibilityMenu"));
  if (!model_ || !model_->columnCatalog())
    return menu;
  const auto *catalog = model_->columnCatalog();
  for (int i = 0; i < catalog->count; ++i) {
    const auto &c = catalog->cols[i];
    const auto id = zpf_column_id(&c);
    auto *action = menu->addAction(ZpfFolderModel::columnCaption(c));
    action->setData(QVariant::fromValue<qlonglong>(id));
    action->setCheckable(true);
    for (const auto &record : column_state_)
      if (record.id == id)
        action->setChecked(record.visible);
    action->setEnabled(!(c.flags & (ZPF_COL_FLAG_NAME | ZPF_COL_FLAG_ABSENT)) && model_->columnsAvailable());
    if (!model_->columnsAvailable())
      action->setToolTip(zpfTr("Operation is not supported."));
    else if (c.flags & ZPF_COL_FLAG_ABSENT)
      action->setToolTip(zpfTr("Column value unavailable: %1").arg(QString::fromUtf8(c.gap)));
    connect(action, &QAction::triggered, this, [this, id]() { toggleColumn(id); });
  }
  return menu;
}
void ZpfFolderView::toggleColumn(int64_t id) {
  if (!model_ || id == 1 || !model_->columnsAvailable())
    return;
  if (model_->hasView()) {
    // The view decides (zpf_view_toggle): a column shown goes last; hiding
    // the one sorted by sorts by Name. A change it could not save still holds.
    int64_t saved = ZPFM_OK;
    const auto r = model_->toggleColumn(id, &saved);
    if (r != ZPFM_OK) {
      columnFailure(r);
      return;
    }
    loadColumnProfile();
    if (saved != ZPFM_OK)
      columnFailure(saved);
    applyColumnProfile();
    return;
  }
  auto next = column_state_;
  int index = -1;
  for (int i = 0; i < next.size(); ++i)
    if (next[i].id == id)
      index = i;
  if (index < 0)
    return;
  const bool hiding = next[index].visible;
  next[index].visible = !next[index].visible;
  if (next[index].visible) {
    auto record = next.takeAt(index);
    next.append(record);
  }
  // Sort is kept valid before removing its displayed column. A failed save restores it.
  QString error;
  const auto oldSort = model_->sortId();
  const auto oldAsc = model_->sortAscending();
  const auto oldRaw = model_->sortRaw();
  const bool resetSort = oldSort == model_->columnSortId(id) && hiding;
  if (resetSort && !model_->resortTo(ZPFM_SORT_ID_NAME, ZPFM_SORT_ASC, ZPFM_FALSE, &error)) {
    columnFailure(ZPFM_ERR_DATA);
    return;
  }
  const auto r = model_->saveColumns(next);
  if (r != ZPFM_OK) {
    if (resetSort)
      model_->resortTo(oldSort, oldAsc, oldRaw, &error);
    columnFailure(r);
    syncSortIndicator();
    return;
  }
  column_error_.clear();
  horizontalHeader()->setToolTip(QString());
  column_state_ = next;
  applyColumnProfile();
}
// The shown columns as the header shows them now, in its order, with their
// widths: the view keeps them (zpf_view_arrange), as upstream reads them from
// the list when it saves.
bool ZpfFolderView::eventFilter(QObject *watched, QEvent *event) {
  if (watched == horizontalHeader()->viewport() && event->type() == QEvent::MouseButtonRelease &&
      arrange_pending_) {
    arrange_pending_ = false;
    QTimer::singleShot(0, this, [this] { arrangeColumns(); });
  }
  return QTableView::eventFilter(watched, event);
}
void ZpfFolderView::arrangeColumns() {
  if (syncing_columns_ || !model_ || !model_->hasView() || !model_->columnsAvailable())
    return;
  QVector<ZpfmColumnState> shown;
  for (int visual = 0; visual < horizontalHeader()->count(); ++visual) {
    const int section = horizontalHeader()->logicalIndex(visual);
    if (const auto *c = model_->columnAt(section))
      shown.append({zpf_column_id(c), 1, std::max(1, columnWidth(section))});
  }
  int64_t saved = ZPFM_OK;
  const auto r = model_->arrangeColumns(shown, &saved);
  if (r != ZPFM_OK || saved != ZPFM_OK) {
    columnFailure(r != ZPFM_OK ? r : saved);
    return;
  }
  // The state is the view's once read; a read that fails is said, the state
  // kept (the view's read fails only for memory, which ends 7zpfm).
  QVector<ZpfmColumnState> state;
  if (const int64_t read = model_->loadColumns(&state); read != ZPFM_OK) {
    columnFailure(read);
    return;
  }
  column_error_.clear();
  horizontalHeader()->setToolTip(QString());
  column_state_ = state;
}
void ZpfFolderView::saveColumnWidth(int section, int width) {
  if (model_ && model_->hasView()) {
    // A width dragged with the mouse is kept once the button is released,
    // not at each step of the drag.
    if (QApplication::mouseButtons() & Qt::LeftButton)
      arrange_pending_ = true;
    else
      arrangeColumns();
    return;
  }
  if (syncing_columns_ || !model_ || !model_->columnsAvailable() || width < 1)
    return;
  const auto *c = model_->columnAt(section);
  if (!c)
    return;
  auto next = column_state_;
  for (auto &record : next)
    if (record.id == zpf_column_id(c))
      record.width = width;
  const auto r = model_->saveColumns(next);
  if (r != ZPFM_OK) {
    columnFailure(r);
    applyColumnProfile();
    return;
  }
  column_error_.clear();
  horizontalHeader()->setToolTip(QString());
  column_state_ = next;
}
