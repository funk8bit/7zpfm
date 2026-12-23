// ZpfFolderModel (folder_model.h): the focus, the selection and the marks,
// which the core keeps.
#include "folder_model.h"
#include "engine_text.h"
#include <climits>
#include "engine_error.h"
#include "localisation.h"
#include <QHash>
#include <QByteArray>
#include <QStringList>
#include <new>
#include "display/zpfm_display.h"
bool ZpfFolderModel::moveFocusOnly(int64_t item, QString *error) {
  const auto rc = selAvailable() ? zpf_display_focus(folder_, item) : ZPFM_ERR_NOT_SUPPORTED;
  if (rc != ZPFM_OK) {
    if (error)
      *error = zpfFrontendText(ZPF_FRONTEND_TEXT_MOVE_FOCUS, zpfEngineError(rc));
    return false;
  }
  if (rowCount() && columnCount())
    emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
  emit selectionChanged();
  return true;
}

void ZpfFolderModel::clearMarks() {
  if (!selAvailable())
    return;
  if (nativeIdentities())
    zpf_display_clear(folder_, options_.alternative != 0 ? 1 : 0);
  else
    ZPF_CALL(link_, folder_sel_apply)(folder_, ZPFM_SEL_OP_SELECT_ALL, ZPFM_FALSE);
  selectionMoved();
}

/* ---- selection tri-state: reads and applies through the seam, zero
 * local storage. A refused reader is -1/false, never a stale guess. ---- */

bool ZpfFolderModel::selAvailable() const {
  return folder_ != nullptr && link_ != nullptr && (link_->caps & ZPFM_CAP_SELECTION) != 0 &&
         ZPF_HAS(link_, folder_sel_apply);
}

int64_t ZpfFolderModel::selFocus(int64_t *result) const {
  if (result)
    *result = ZPFM_OK;
  if (!selAvailable()) {
    return -1;
  }
  int64_t item = -1;
  const int64_t read = ZPF_CALL(link_, folder_sel_focus)(folder_, &item);
  if (result)
    *result = read;
  return read == ZPFM_OK ? item : -1;
}

bool ZpfFolderModel::selApply(int64_t op, int64_t arg, QString *error) {
  if (!selAvailable()) {
    if (error) {
      *error = zpfTr("Operation is not supported.");
    }
    return false;
  }
  // Select All, Deselect All and Invert change the marks alone in
  // alternative selection mode (zpf_display_marks); an injected engine has
  // the link's operations only.
  const int64_t r = (op == ZPFM_SEL_OP_SELECT_ALL || op == ZPFM_SEL_OP_INVERT) && nativeIdentities()
                        ? zpf_display_marks(folder_, op, arg, options_.alternative != 0 ? 1 : 0)
                        : ZPF_CALL(link_, folder_sel_apply)(folder_, op, arg);
  if (r != ZPFM_OK) {
    if (error) {
      *error = zpfEngineError(r);
    }
    return false;
  }
  if (rowCount() > 0 && columnCount() > 0)
    emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
                     {SelMarkedRole, SelOsRole, SelFocusRole});
  emit selectionChanged();
  return true;
}

// A key or a press on the list, as upstream's list control takes it
// (zpf_display_key, zpf_display_press, zpf_display_right_press); NOT_SUPPORTED: not a list key.
int64_t ZpfFolderModel::displayKey(int64_t key, int64_t modifiers, const ZpfListGeometry &geometry,
                                   int64_t *showRow) {
  *showRow = -1;
  const int64_t r =
      selAvailable() ? zpf_display_key(folder_, key, modifiers, &geometry, showRow) : ZPFM_ERR_NOT_SUPPORTED;
  if (r == ZPFM_OK)
    selectionMoved();
  return r;
}
int64_t ZpfFolderModel::displayPress(int64_t row, int64_t modifiers, bool alternative) {
  const int64_t r = selAvailable() ? zpf_display_press(folder_, row, modifiers, alternative ? 1 : 0)
                                   : ZPFM_ERR_NOT_SUPPORTED;
  if (r == ZPFM_OK)
    selectionMoved();
  return r;
}
int64_t ZpfFolderModel::displayRightPress(int64_t row, bool alternative) {
  const int64_t r =
      selAvailable() ? zpf_display_right_press(folder_, row, alternative ? 1 : 0) : ZPFM_ERR_NOT_SUPPORTED;
  if (r == ZPFM_OK)
    selectionMoved();
  return r;
}
int64_t ZpfFolderModel::displayBand(int64_t phase, const std::vector<int64_t> &rows, int64_t modifiers) {
  const int64_t r = selAvailable()
                        ? zpf_display_band(folder_, phase, rows.data(), int64_t(rows.size()), modifiers)
                        : ZPFM_ERR_NOT_SUPPORTED;
  if (r == ZPFM_OK && phase == ZPF_BAND_MOVE)
    selectionMoved();
  return r;
}
void ZpfFolderModel::selectionMoved() {
  if (rowCount() > 0 && columnCount() > 0)
    emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
                     {SelMarkedRole, SelOsRole, SelFocusRole});
  emit selectionChanged();
}

bool ZpfFolderModel::selTypeAvailable() const {
  return selAvailable() && ZPF_HAS(link_, selection_type) && (selFocus() >= 0 || parentFocused());
}
bool ZpfFolderModel::selType(bool select, bool alternative, QString *error) {
  const auto rc = selTypeAvailable() ? ZPF_CALL(link_, selection_type)(folder_, select, alternative)
                                     : ZPFM_ERR_NOT_SUPPORTED;
  if (rc != ZPFM_OK) {
    if (error)
      *error = zpfTr("Selection mask refused: %1").arg(zpfEngineError(rc));
    return false;
  }
  if (rowCount() && columnCount())
    emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
                     {SelMarkedRole, SelOsRole, SelFocusRole});
  emit selectionChanged();
  return true;
}

bool ZpfFolderModel::selMask(const QString &mask, bool select, QString *error) {
  QByteArray typed;
  int64_t r = zpfEngineText(mask, &typed);
  // In alternative selection mode the marks alone (zpf_display_mask); an
  // injected engine has the link's operations only.
  if (r == ZPFM_OK)
    r = !selAvailable() ? ZPFM_ERR_NOT_SUPPORTED
        : nativeIdentities()
            ? zpf_display_mask(folder_, typed.constData(), select, options_.alternative != 0 ? 1 : 0)
        : ZPF_HAS(link_, folder_sel_mask)
            ? ZPF_CALL(link_, folder_sel_mask)(folder_, typed.constData(), select)
            : ZPFM_ERR_NOT_SUPPORTED;
  if (r != ZPFM_OK) {
    if (error)
      *error = zpfTr("Selection mask refused: %1").arg(zpfEngineError(r));
    return false;
  }
  if (rowCount() > 0 && columnCount() > 0)
    emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
                     {SelMarkedRole, SelOsRole, SelFocusRole});
  emit selectionChanged();
  return true;
}

int64_t ZpfFolderModel::selCount(int64_t what, int64_t *result) const {
  int64_t counted = ZPFM_OK, n = -1;
  if (selAvailable() && (counted = ZPF_CALL(link_, folder_sel_count)(folder_, what, &n)) != ZPFM_OK)
    n = -1;
  if (result)
    *result = counted;
  return n;
}

bool ZpfFolderModel::selContains(int64_t what, int64_t item) const {
  if (!selAvailable()) {
    return false;
  }
  return ZPF_CALL(link_, folder_sel_contains)(folder_, what, item) == ZPFM_TRUE;
}

QVector<int64_t> ZpfFolderModel::selItems(int64_t what, int64_t *result) const {
  *result = ZPFM_OK;
  if (!selAvailable())
    return {};
  // The list is as long as the selection: one that cannot be held refuses
  // what asked for it, as GTK's selectedNames.
  try {
    int64_t count = 0;
    if ((*result = zpf_display_selection(folder_, what, nullptr, 0, &count)) != ZPFM_OK || count <= 0)
      return {};
    if (count > INT_MAX) {
      *result = ZPFM_ERR_NO_MEM;
      return {};
    }
    QVector<int64_t> items(static_cast<int>(count), -1);
    int64_t copied = 0;
    if ((*result = zpf_display_selection(folder_, what, items.data(), count, &copied)) != ZPFM_OK)
      return {};
    items.resize(static_cast<int>(qMin(copied, count)));
    return items;
  } catch (const std::bad_alloc &) {
    *result = ZPFM_ERR_NO_MEM;
    return {};
  }
}

QStringList ZpfFolderModel::selNames(int64_t what, int64_t *result) const {
  QStringList names;
  int64_t read = ZPFM_OK;
  try {
    for (const auto item : selItems(what, &read)) {
      names.append(itemName(item, &read));
      if (read != ZPFM_OK)
        break;
    }
  } catch (const std::bad_alloc &) {
    read = ZPFM_ERR_NO_MEM;
  }
  if (read != ZPFM_OK)
    names.clear();
  if (result)
    *result = read;
  return names;
}

QVector<int> ZpfFolderModel::rowsOfItems(const QVector<int64_t> &items) const {
  // Display rows: ".." is row 0 while shown.
  QHash<int64_t, int> rows;
  rows.reserve(order_.size());
  for (int row = 0; row < order_.size(); ++row)
    rows.insert(order_.at(row), row + (dots_ ? 1 : 0));
  QVector<int> result;
  result.reserve(items.size());
  for (const auto item : items)
    result.append(rows.value(item, -1));
  return result;
}

int64_t ZpfFolderModel::selItemAt(int64_t what, int64_t pos, int64_t *result) const {
  if (result)
    *result = ZPFM_OK;
  if (!selAvailable()) {
    return -1;
  }
  int64_t item = -1;
  const int64_t read = ZPF_CALL(link_, folder_sel_at)(folder_, what, pos, &item);
  if (result)
    *result = read;
  return read == ZPFM_OK ? item : -1;
}
