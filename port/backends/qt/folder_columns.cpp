// ZpfFolderModel (folder_model.h): the columns, the provider's metadata
// columns and their values, and sorting.
#include "folder_model.h"
#include "engine_error.h"
#include "../../core/os/fatal_exit.hpp"
#include "localisation.h"
#include "metadata/zpfm_metadata.h"
#include <QByteArray>
#include <QStringList>
#include "folder_metadata.h"

// A view's change whose save (*saved) ran out of memory ends 7zpfm at the
// fatal exit: the record is a small display setting saved outside any
// operation. Any other failure of the save is said, the change kept.
static void endIfSaveOutOfMemory(int64_t saved) {
  if (saved == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
}

std::shared_ptr<ZpfFolderModel::MetadataColumns>
ZpfFolderModel::prepareMetadata(ZpfmFolder *folder, int64_t provider, QString *error, int64_t *failure) {
  if (!ZPF_HAS(link_, metadata_open))
    return {};
  auto result = std::make_shared<MetadataColumns>();
  result->close = ZPF_CALL(link_, metadata_close);
  auto rc = ZPF_CALL(link_, metadata_open)(folder, &result->handle);
  if (rc == ZPFM_OK) {
    const auto count = ZPF_CALL(link_, metadata_count)(result->handle);
    if (count < 0)
      rc = count;
    for (int64_t i = 0; rc == ZPFM_OK && i < count; ++i) {
      ZpfMetadataColumn field{};
      rc = ZPF_CALL(link_, metadata_column)(result->handle, i, &field);
      if (rc != ZPFM_OK)
        break;
      if (field.id == ZPF_META_IsDir)
        continue; // row/icon state, not a reference header
      const bool name = field.id == ZPF_META_Name;
      int flags = name ? ZPF_COL_FLAG_NAME : 0;
      if (field.flags & ZPF_META_NAMED)
        flags |= ZPF_COL_FLAG_LITERAL;
      if (!(field.flags & ZPF_META_SORTABLE))
        flags |= ZPF_COL_FLAG_UNSORTABLE;
      if (field.kind == ZPF_META_UNKNOWN)
        flags |= ZPF_COL_FLAG_ABSENT;
      const char *key = name ? "NAME" : "METADATA";
      result->catalog.append({field.name, key, zpf_column_public_property(field.id),
                              field.kind == ZPF_META_UNKNOWN ? "unsupported-encoding" : nullptr,
                              name ? 160 : 100, flags, field.id,
                              zpf_column_metadata_state(field.id, provider == ZPFM_PROVIDER_FS)});
    }
  }
  if (rc != ZPFM_OK) {
    if (error)
      *error = zpfTr("Cannot read provider columns: %1").arg(zpfEngineError(rc));
    *failure = rc;
    return {};
  }
  // The order and the columns shown are the panel's view (zpf_view_open).
  result->defaults = result->catalog;
  const char *profile = provider == ZPFM_PROVIDER_FS        ? "fs"
                        : provider == ZPFM_PROVIDER_VOLUMES ? "volumes"
                                                            : "archive-provider";
  result->catalogTable = {profile, result->catalog.constData(), int(result->catalog.size()), ""};
  result->defaultTable = {profile, result->defaults.constData(), int(result->defaults.size()), ""};
  return result;
}
const ZpfColumnTable *ZpfFolderModel::columnCatalog() const {
  return metadata_ ? &metadata_->catalogTable : zpf_column_catalog(table_);
}
QString ZpfFolderModel::columnCaption(const ZpfColumn &column) {
  return column.flags & ZPF_COL_FLAG_LITERAL ? QString::fromUtf8(column.title) : zpfTr(column.title);
}
int64_t ZpfFolderModel::columnSortId(int64_t stateId) const {
  const auto *catalog = columnCatalog();
  if (catalog)
    for (int i = 0; i < catalog->count; ++i)
      if (zpf_column_id(&catalog->cols[i]) == stateId)
        return catalog->cols[i].prop;
  return -1;
}

/* --------------------------------------------------------------- column table */

const ZpfColumn *ZpfFolderModel::columnAt(int section) const {
  if (!table_ || section < 0 || section >= columns_.size()) {
    return nullptr;
  }
  return &columns_[section];
}

QStringList ZpfFolderModel::gapLines() const {
  QStringList out;
  if (!table_) {
    return out;
  }
  for (int c = 0; c < columns_.size(); c++) {
    const ZpfColumn &col = columns_[c];
    if (col.flags & ZPF_COL_FLAG_ABSENT) {
      out << QStringLiteral("%1:%2").arg(QString::fromUtf8(col.gap),
                                         QString::fromUtf8(zpf_column_gap_reason(ZPFM_ERR_NOT_SUPPORTED)));
    }
  }
  return out;
}

bool ZpfFolderModel::canSort(int64_t id) const {
  if (!folder_ || !link_ || !(link_->caps & ZPFM_CAP_RESORT))
    return false;
  // Type is derived from names by the core comparator, even when the provider
  // does not enumerate an Extension metadata column (notably filesystem/ZIP).
  if (id == ZPFM_SORT_ID_EXT)
    return ZPF_HAS(link_, folder_resort);
  if (id == ZPF_COLUMN_METADATA_SORT_BASE)
    return ZPF_HAS(link_, metadata_resort);
  const auto *catalog = columnCatalog();
  if (!catalog)
    return false;
  for (int i = 0; i < catalog->count; ++i) {
    const auto &c = catalog->cols[i];
    if (c.prop == id && !(c.flags & (ZPF_COL_FLAG_ABSENT | ZPF_COL_FLAG_UNSORTABLE)))
      return c.metadata ? ZPF_HAS(link_, metadata_resort) : ZPF_HAS(link_, folder_resort);
  }
  return false;
}

bool ZpfFolderModel::resortTo(int64_t sortId, int64_t ascending, int64_t raw, QString *error) {
  if (!folder_) {
    if (error) {
      *error = zpfTr("no folder open");
    }
    return false;
  }
  const bool unsorted = sortId == ZPF_COLUMN_METADATA_SORT_BASE;
  if (unsorted && !canSort(sortId)) {
    if (error)
      *error = zpfTr("Operation is not supported.");
    return false;
  }
  int64_t metadataId = 0;
  if (metadata_)
    for (const auto &c : metadata_->catalog)
      if (c.prop == sortId) {
        metadataId = c.metadata;
        break;
      }
  // The view sorts and remembers it for the folder type (zpf_view_sort);
  // Type sorts by the names' extensions whether or not a column holds them.
  int64_t saved = ZPFM_OK;
  if (view_ && !unsorted && !metadataId && sortId == ZPFM_SORT_ID_EXT)
    metadataId = ZPF_META_Extension;
  const int64_t r =
      view_ && (unsorted || metadataId)
          ? zpf_view_sort(view_, folder_, unsorted ? ZPF_META_NoProperty : metadataId, ascending, &saved)
      : view_                    ? ZPFM_ERR_NOT_SUPPORTED
      : (unsorted || metadataId) ? ZPF_CALL(link_, metadata_resort)(folder_, metadataId, ascending)
                                 : ZPF_CALL(link_, folder_resort)(folder_, sortId, ascending, raw);
  endIfSaveOutOfMemory(saved);
  if (r != ZPFM_OK) {
    /* zpfm.h: on failure the engine's triple and vector keep their values, and so do ours. */
    if (error) {
      *error = zpfEngineError(r);
    }
    last_error_ = error ? *error : zpfEngineError(r);
    return false;
  }
  QVector<int64_t> vec;
  int64_t num = 0;
  QString vecErr;
  if (!readVector(folder_, &vec, &num, &vecErr)) {
    if (error) {
      *error = vecErr;
    }
    last_error_ = vecErr;
    return false;
  }
  applyVector(vec, num);
  emit headerDataChanged(Qt::Horizontal, 0, table_ ? columns_.size() - 1 : 0);
  if (saved != ZPFM_OK) {
    settingsWarning_ = zpfFrontendText(ZPF_FRONTEND_TEXT_SAVE_DISPLAY);
    emit refreshStateChanged();
  }
  emit sortChanged();
  return true;
}

int64_t ZpfFolderModel::metadataIdOf(int64_t stateId) const {
  if (metadata_)
    for (const auto &c : metadata_->catalog)
      if (zpf_column_id(&c) == stateId)
        return c.metadata;
  return -1;
}

int64_t ZpfFolderModel::toggleColumn(int64_t stateId, int64_t *saved) {
  const int64_t id = metadataIdOf(stateId);
  if (!view_ || !folder_ || id < 0)
    return ZPFM_ERR_NOT_SUPPORTED;
  const int64_t r = zpf_view_toggle(view_, folder_, id, saved);
  if (saved)
    endIfSaveOutOfMemory(*saved);
  if (r != ZPFM_OK)
    return r;
  // Hiding the column sorted by sorts by Name: the rows follow, or their
  // read's failure is the result, as a resort's is.
  QVector<int64_t> vec;
  int64_t num = 0, read = ZPFM_OK;
  if (!readVector(folder_, &vec, &num, nullptr, &read))
    return read;
  applyVector(vec, num);
  emit sortChanged();
  return ZPFM_OK;
}

int64_t ZpfFolderModel::arrangeColumns(const QVector<ZpfmColumnState> &shown, int64_t *saved) {
  if (!view_)
    return ZPFM_ERR_NOT_SUPPORTED;
  QVector<ZpfViewColumn> columns;
  for (const auto &c : shown) {
    const int64_t id = metadataIdOf(c.id);
    if (id < 0)
      return ZPFM_ERR_INVALID_ARG;
    columns.append({id, 1, c.width});
  }
  const int64_t r = zpf_view_arrange(view_, columns.constData(), columns.size(), saved);
  if (saved)
    endIfSaveOutOfMemory(*saved);
  return r;
}

bool ZpfFolderModel::resortDefault(int column, QString *error) {
  const ZpfColumn *col = columnAt(column);
  if (!col) {
    const QString why = zpfTr("sort column %1 out of range").arg(column);
    last_error_ = why;
    if (error) {
      *error = why;
    }
    return false;
  }
  if (col->flags & (ZPF_COL_FLAG_ABSENT | ZPF_COL_FLAG_UNSORTABLE)) {
    // As the core refuses a column it cannot sort (zpf_view_sort).
    const QString why = zpfEngineError(ZPFM_ERR_NOT_SUPPORTED);
    last_error_ = why;
    if (error) {
      *error = why;
    }
    return false;
  }
  QString err;
  if (!resortTo(col->prop, ZPFM_SORT_DEFAULT, ZPFM_SORT_RAW_AUTO, &err)) {
    last_error_ = err;
    if (error) {
      *error = err;
    }
    return false;
  }
  if (error) {
    error->clear();
  }
  return true;
}

void ZpfFolderModel::sort(int column, Qt::SortOrder order) {
  const ZpfColumn *col = columnAt(column);
  if (!col) {
    last_error_ = zpfTr("sort column %1 out of range").arg(column);
    return;
  }
  if (col->flags & (ZPF_COL_FLAG_ABSENT | ZPF_COL_FLAG_UNSORTABLE)) {
    last_error_ = zpfEngineError(ZPFM_ERR_NOT_SUPPORTED);
    return;
  }
  QString err;
  if (!resortTo(col->prop, order == Qt::DescendingOrder ? ZPFM_SORT_DESC : ZPFM_SORT_ASC, ZPFM_SORT_RAW_AUTO,
                &err)) {
    last_error_ = err;
  }
}

int64_t ZpfFolderModel::loadColumns(QVector<ZpfmColumnState> *state) const {
  if (!columnsAvailable())
    return ZPFM_ERR_NOT_SUPPORTED;
  if (view_ && metadata_) {
    // The view's columns: the shown ones in their order, then the hidden ones.
    QVector<ZpfViewColumn> columns;
    if (const int64_t r = viewColumns(view_, &columns); r != ZPFM_OK)
      return r;
    state->clear();
    for (const auto &c : columns)
      for (const auto &known : metadata_->catalog)
        if (known.metadata == c.id) {
          state->append({zpf_column_id(&known), c.visible, c.width});
          break;
        }
    return ZPFM_OK;
  }
  int64_t n = 0, r = ZPF_CALL(link_, folder_columns_load)(folder_, nullptr, 0, &n);
  if (r || n < 0 || n > 256)
    return r ? r : ZPFM_ERR_DATA;
  state->resize(n);
  return n ? ZPF_CALL(link_, folder_columns_load)(folder_, state->data(), n, &n) : ZPFM_OK;
}
int64_t ZpfFolderModel::viewColumns(const ZpfView *view, QVector<ZpfViewColumn> *out) {
  int64_t n = 0;
  int64_t r = zpf_view_columns(view, nullptr, 0, &n);
  if (r == ZPFM_OK) {
    out->resize(int(n));
    r = zpf_view_columns(view, out->data(), n, &n);
  }
  if (r == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  if (r != ZPFM_OK)
    out->clear();
  return r;
}
int64_t ZpfFolderModel::saveColumns(const QVector<ZpfmColumnState> &state) const {
  return columnsAvailable() ? ZPF_CALL(link_, folder_columns_save)(folder_, state.constData(), state.size())
                            : ZPFM_ERR_NOT_SUPPORTED;
}
void ZpfFolderModel::projectColumns(const QVector<ZpfmColumnState> &state) {
  QVector<ZpfColumn> next;
  const auto *catalog = columnCatalog();
  if (!catalog)
    return;
  for (const auto &record : state)
    if (record.visible)
      for (int i = 0; i < catalog->count; ++i)
        if (zpf_column_id(&catalog->cols[i]) == record.id) {
          auto c = catalog->cols[i];
          c.width = int(record.width);
          next.append(c);
          break;
        }
  // Name first, as upstream's list keeps it; the state's order is the
  // header's (ZpfFolderView::applyHeaderOrder).
  for (int i = 1; i < next.size(); ++i)
    if (next[i].flags & ZPF_COL_FLAG_NAME)
      next.move(i, 0);
  if (next.isEmpty() || !(next[0].flags & ZPF_COL_FLAG_NAME))
    return;
  beginResetModel();
  columns_ = next;
  endResetModel();
}

QVariant ZpfFolderModel::metadataValue(int64_t item, const ZpfColumn &col, int role) const {
  if (role == MetadataIdRole)
    return QVariant::fromValue<qlonglong>(col.metadata);
  if (role == GapReasonRole)
    return col.flags & ZPF_COL_FLAG_ABSENT ? QVariant(QStringLiteral("unsupported-encoding")) : QVariant();
  // A cell has no tooltip of its own, as upstream's list.
  if (role != ValueRole && role != ValueKindRole && role != ValueErrorRole && role != Qt::DisplayRole &&
      role != Qt::EditRole)
    return {};
  ZpfMetadataValue value{};
  const auto rc = zpf_read_text(metadataText_, &value, ZPF_CALL(link_, metadata_get), metadata_->handle, item,
                                col.metadata);
  if (role == ValueErrorRole)
    return QVariant::fromValue<qlonglong>(rc);
  // A value is as long as the archive made it (a comment, a path): out of
  // memory leaves the view unlisted, saying so.
  if (rc == ZPFM_ERR_NO_MEM) {
    unlistView(rc);
    return {};
  }
  // A name is never replaced by an error: Name shows the row's name, read
  // through the item API as ValueRole and the operations read it, and shown
  // as the panel shows names (shownName: "100%.txt", not its NAME
  // "100%25.txt"); another column says why it is empty. A name that cannot
  // be read or shown leaves the view unlisted, saying why.
  if (rc != ZPFM_OK && col.metadata == ZPF_META_Name) {
    if (role == ValueKindRole)
      return {};
    const QVariant name = readValue(item, ZPFM_ITEM_PROP_NAME);
    return role == ValueRole || !name.isValid() ? name : QVariant(shownName(name.toString()));
  }
  if (rc != ZPFM_OK) {
    return role == Qt::DisplayRole ? QVariant(zpfTr("Cannot read metadata: %1").arg(zpfEngineError(rc)))
                                   : QVariant();
  }
  if (role == ValueKindRole)
    return QVariant::fromValue<qlonglong>(value.kind);
  if (value.kind == ZPFM_KIND_NONE)
    return {};
  if (role == ValueRole) {
    // NAME/PATH operation identities are read only through the frozen item API.
    if (col.metadata == ZPF_META_Name)
      return readValue(item, ZPFM_ITEM_PROP_NAME);
    switch (value.kind) {
    case ZPFM_KIND_STR:
      return QString::fromUtf8(value.text);
    case ZPFM_KIND_BOOL:
      return value.number != 0;
    case ZPFM_KIND_I64:
      return QVariant::fromValue<qlonglong>(value.number);
    case ZPFM_KIND_BYTES:
      return QByteArray(static_cast<const char *>(value.bytes), value.byte_count);
    default:
      return QVariant::fromValue<qulonglong>(value.number);
    }
  }
  if (value.kind == ZPFM_KIND_BOOL)
    return value.number ? QStringLiteral("+") : QStringLiteral("-");
  if (value.kind == ZPFM_KIND_STR)
    return QString::fromUtf8(value.text);
  if (value.kind == ZPF_META_TIME)
    return timeText(static_cast<quint64>(value.number), value.precision, value.nanosecond_tail,
                    options_.time_precision);
  return QString::fromUtf8(value.display ? value.display : "");
}
