#include "../../abi/text/zpfm_text.h"
/* folder_model.cpp — the seam-backed table model.
 *
 * Every number in this file is read from the seam; not one row order is decided here.
 * See folder_model.h for the three rules; model_test proves the no-comparator claim
 * behaviourally. Its other parts, by responsibility: folder_navigation.cpp,
 * folder_refresh.cpp, folder_columns.cpp, folder_selection.cpp and
 * folder_modes.cpp.
 */
#include "folder_model.h"
#include <climits>
#include "../../abi/archive/zpfm_operation_mutation.h"
#include "../../abi/transfer/zpfm_transfer_run.h"
#include "folder_watch.h"
#include "engine_error.h"
#include "navigation/zpfm_navigation.h"
#include "../../abi/launch/zpfm_external.h"
#include "../../core/os/fatal_exit.hpp"
#include "archive/zpfm_operation_read.h"
#include "localisation.h"
#include "plain_message.h"
#include "metadata/zpfm_metadata.h"
#include <QApplication>
#include <QHash>
#include <QProgressDialog>
#include <QInputDialog>
#include <QLineEdit>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QPushButton>
#include <QSocketNotifier>
#include <QTimer>
#include <algorithm>

#include <QByteArray>
#include <QDateTime>
#include <QSize>
#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QIcon>
#include <QStyle>
#include "native_display.h"
#include <QSet>
#include "localisation.h"

namespace {
QSet<ZpfFolderModel *> refreshModels;
}

namespace {

/* A time as upstream's panel shows it (zpf_display_time): the Time menu's
 * level, capped by the value's own precision; blank for a zero time. */
QString formatTime(quint64 filetime, int64_t precision, int64_t tail, int64_t level, bool utc) {
  char text[64];
  const auto size = zpf_display_time(filetime, precision, tail, level, utc ? 1 : 0, text, sizeof text);
  return size > 0 && size <= int64_t(sizeof text) ? QString::fromLatin1(text) : QString();
}

/* zpfm.h carries bool as int64 with exactly ZPFM_TRUE/ZPFM_FALSE; anything else is not a
 * bool the engine sent, so it is reported as false rather than guessed true. */
bool toBool(qint64 v) {
  return v == 1;
}

QString hex8(quint64 v) {
  return QString::number(v & Q_UINT64_C(0xFFFFFFFF), 16).rightJustified(8, QLatin1Char('0')).toUpper();
}

} /* namespace */

ZpfFolderModel::ZpfFolderModel(QObject *parent)
    : QAbstractTableModel(parent), link_(nullptr), ctx_(nullptr), folder_(nullptr), table_(nullptr),
      num_items_(0) {
  refreshModels.insert(this);
  // The route and Tree view's expansions are small allocations that have
  // to work: one that fails takes the fatal exit, as the GTK panel's.
  if (zpf_route_new(&route_) != ZPFM_OK || zpf_tree_new(&tree_) != ZPFM_OK)
    zpf::out_of_memory_exit();
  refreshTimer_.setSingleShot(true);
  refreshTimer_.setInterval(int(ZPF_REFRESH_WAIT_MS)); // at least; then as long as the last refresh took
  // Rows listed again are not the ones a failed name was to unlist
  // (shownName).
  connect(this, &QAbstractItemModel::modelReset, this, [this] { unlistWhy_ = ZPFM_OK; });
  watch_ = std::make_unique<ZpfFolderWatch>();
  // Qt watches the instance's descriptor. One whose reading failed is only
  // disabled: its notifier may be the one that called.
  watch_->watchDescriptor = [this](int fd) {
    if (fd < 0) {
      if (watchNotifier_)
        watchNotifier_->setEnabled(false);
      return;
    }
    watchNotifier_.reset();
    watchNotifier_ = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read);
    connect(watchNotifier_.get(), &QSocketNotifier::activated, this, [this] { watch_->read(); });
  };
  watch_->changed = [this](int error) {
    if (!error) {
      scheduleRefresh();
      return;
    }
    // Reading the watch failed: say so; the next refresh sets it again.
    const auto warning = zpfFrontendText(ZPF_FRONTEND_TEXT_WATCH, folderPath(), zpfSystemError(error));
    watchWarning_ = watchWarning_.isEmpty() ? warning : watchWarning_ + " " + warning;
    emit refreshStateChanged();
  };
  connect(this, &ZpfFolderModel::folderChanged, this, [this] {
    if (!refreshing_) {
      // Another location: a slow refresh of the last one sets no wait here.
      refreshTimer_.setInterval(int(ZPF_REFRESH_WAIT_MS));
      rebuildWatches();
    }
  });
  connect(&refreshTimer_, &QTimer::timeout, this, [this] {
    if (!autoRefresh_ || !isOpen())
      return;
    // Operation/dialog workers may own a snapshot or be committing an archive.
    // Never reopen while a modal operation or its prompts are alive.
    if (QApplication::activeModalWidget() || nameEdited || refreshing_ || navigating_) {
      scheduleRefresh();
      return;
    }
    // Under changes that never stop, the next refresh waits at least as long
    // as this one took: a slow listing leaves the window at least half its time.
    QElapsedTimer took;
    took.start();
    QString error;
    // Upstream's timer refresh (OnTimer) is the one listing that is not a
    // visit in the folders history (RefreshListCtrl, CalledFromTimer).
    timerRefresh_ = true;
    refresh(&error);
    timerRefresh_ = false;
    refreshTimer_.setInterval(static_cast<int>(std::max<qint64>(ZPF_REFRESH_WAIT_MS, took.elapsed())));
  });
}

ZpfFolderModel::~ZpfFolderModel() {
  refreshModels.remove(this);
  // The nested levels shown end their holds.
  zpf_route_free(route_);
  // Metadata refers to the folder. An owned worker context closes its folder
  // with it; folders on the borrowed context stay with that context's owner.
  metadata_.reset();
  ctxRef_.reset();
  zpf_view_free(view_);
  zpf_tree_free(tree_);
}

void ZpfFolderModel::useContext(ContextRef next) {
  ctxRef_ = std::move(next);
  ctx_ = ctxRef_.get();
}

void ZpfFolderModel::readPanelOptions() {
  optionsWarning_.clear();
  if (link_ && ZPF_HAS(link_, settings_get)) {
    const char *failed = nullptr;
    const auto rc = zpf_panel_options(ZPF_CALL(link_, settings_get), &options_, &failed);
    if (rc != ZPFM_OK)
      optionsWarning_ = zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_PANEL, failed, rc);
  }
}

void ZpfFolderModel::loadDisplayOptions() {
  const bool dots = options_.show_dots != 0;
  readPanelOptions();
  // Show ".." item changed: the folder listed again, as upstream's
  // RefreshAllPanels after Options.
  if (folder_ && (options_.show_dots != 0) != dots)
    refresh(nullptr);
  emit refreshStateChanged();
  if (rowCount() && columnCount())
    emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
}

QString ZpfFolderModel::lastingWarning() const {
  if (optionsWarning_.isEmpty() || settingsWarning_.isEmpty())
    return optionsWarning_ + settingsWarning_;
  return optionsWarning_ + " " + settingsWarning_;
}

QString ZpfFolderModel::refreshWarning() const {
  QString said = lastingWarning();
  for (const QString &part : {refreshWarning_, displayWarning_, watchWarning_})
    if (!part.isEmpty())
      said += (said.isEmpty() ? QString() : QStringLiteral(" ")) + part;
  return said;
}

// As upstream's menu item, the choice applies to every panel until 7zpfm
// closes; one that cannot be saved is said.
bool ZpfFolderModel::setAutoRefresh(bool enabled, QString *error) {
  const auto rc = link_ && ZPF_HAS(link_, settings_set)
                      ? zpf_refresh_setting_save(ZPF_CALL(link_, settings_set), enabled ? 1 : 0)
                      : ZPFM_ERR_NOT_SUPPORTED;
  if (rc != ZPFM_OK && error)
    *error = zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_DISPLAY, "", rc);
  for (auto *model : refreshModels) {
    model->autoRefresh_ = enabled;
    model->settingsWarning_.clear();
    model->rebuildWatches();
    if (enabled)
      model->scheduleRefresh();
  }
  return rc == ZPFM_OK;
}
bool ZpfFolderModel::setSource(const ZpfEngineLink *link, ZpfmCtx *ctx) {
  // The old source ends as a close ends it: its archive levels left, the
  // route showing nothing, no identity or inspection kept, and the captions
  // released once no view reads them.
  if (!closeFolder())
    return false;
  beginResetModel();
  link_ = link;
  baseCtx_ = ContextRef(ctx, [](ZpfmCtx *) {});
  useContext(baseCtx_);
  readPanelOptions();
  autoRefresh_ = true;
  settingsWarning_.clear();
  refreshWarning_.clear();
  displayWarning_.clear();
  if (link_ && ZPF_HAS(link_, settings_get)) {
    int64_t on = 1;
    const auto rc = zpf_refresh_setting(ZPF_CALL(link_, settings_get), &on);
    autoRefresh_ = on != 0;
    if (rc != ZPFM_OK)
      settingsWarning_ = zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_SETTING, zpfEngineError(rc));
  }
  rebuildWatches();
  last_error_.clear();
  endResetModel();
  return true;
}
int64_t ZpfFolderModel::commandPlan(const char *symbol, const ZpfFolderModel *other, ZpfTextLookup lookup,
                                    void *user, ZpfCommandPlan **plan, ZpfPlanStep *step, int64_t flags,
                                    const char *const *items, int64_t count, int64_t result,
                                    const char *argument) const {
  const QByteArray shown = folderPath().toUtf8();
  const ZpfPlanInput input{0,
                           folder_,
                           other ? other->folder_ : nullptr,
                           flags,
                           argument ? argument : shown.constData(),
                           nullptr,
                           result,
                           items,
                           count};
  return zpf_command_plan(symbol, &input, lookup, user, plan, step);
}
int64_t ZpfFolderModel::commandGate(const char *symbol, int64_t flags, int64_t *reason,
                                    int64_t *detail) const {
  return zpf_command_gate(symbol, folder_, flags, reason, detail);
}
int64_t ZpfFolderModel::commandGates(int64_t count, const char *const *symbols, const int64_t *flags,
                                     int64_t *results, int64_t *reasons, int64_t *details) const {
  return zpf_command_gates(folder_, count, symbols, flags, results, reasons, details);
}
int64_t ZpfFolderModel::writeState(int64_t *caps, int64_t *reason) const {
  return folder_ ? zpf_archive_write_state(folder_, caps, reason) : ZPFM_ERR_NOT_SUPPORTED;
}
std::shared_ptr<ZpfContextSource> ZpfFolderModel::contextSource(const QStringList &names,
                                                                int64_t *result) const {
  std::vector<QByteArray> owned(size_t(names.size()));
  std::vector<const char *> list;
  int64_t r = folder_ ? ZPFM_OK : ZPFM_ERR_INVALID_ARG;
  for (int i = 0; i < names.size() && r == ZPFM_OK; ++i) {
    r = zpfEngineText(names[i], &owned[size_t(i)]);
    list.push_back(owned[size_t(i)].constData());
  }
  ZpfContextSource *made = nullptr;
  if (r == ZPFM_OK)
    r = zpf_context_source(folder_, list.empty() ? nullptr : list.data(), int64_t(list.size()), &made);
  if (result)
    *result = r;
  return std::shared_ptr<ZpfContextSource>(made, zpf_context_source_free);
}
int64_t ZpfFolderModel::contextCheck(const ZpfContextSource *source) const {
  return source ? zpf_context_source_check(source, folder_) : ZPFM_ERR_CHANGED;
}
int64_t ZpfFolderModel::sevenZipMenu(ZpfSevenZipMenu **menu, int64_t *reason, int64_t flags,
                                     int64_t mode) const {
  QByteArray scratch;
  if (folder_)
    return zpf_sevenzip_menu(folder_, flags, mode, zpfTextLookup, &scratch, menu, reason);
  // No folder open: nothing applies.
  *menu = nullptr;
  *reason = 3;
  return ZPFM_OK;
}

/* ---------------------------------------------------------------- engine state */

int64_t ZpfFolderModel::providerKindFor(ZpfmFolder *folder, int64_t *result) const {
  if (result)
    *result = ZPFM_OK;
  if (!folder || !link_) {
    return -1;
  }
  ZpfmProp p;
  const int64_t read = ZPF_CALL(link_, folder_get_prop)(folder, ZPFM_FOLDER_PROP_PROVIDER, &p, nullptr, 0);
  if (read != ZPFM_OK || p.kind != ZPFM_KIND_I64) {
    if (result)
      *result = read != ZPFM_OK ? read : ZPFM_ERR_INTERNAL;
    return -1;
  }
  return p.v.i64;
}

int64_t ZpfFolderModel::providerKind(int64_t *result) const {
  return providerKindFor(folder_, result);
}

bool ZpfFolderModel::readOnly() const {
  if (!folder_ || !link_) {
    return false;
  }
  ZpfmProp p;
  if (ZPF_CALL(link_, folder_get_prop)(folder_, ZPFM_FOLDER_PROP_READ_ONLY, &p, nullptr, 0) != ZPFM_OK ||
      p.kind != ZPFM_KIND_BOOL) {
    return false; /* unanswered is honest false, exactly as zpfm.h documents 107 */
  }
  return toBool(p.v.i64);
}

int64_t ZpfFolderModel::sortId() const {
  if (!folder_ || !link_) {
    return -1;
  }
  // The panel's view holds the sort, as upstream's _sortID: hiding the column
  // sorted by makes it Name while the rows keep their order until the next
  // listing.
  int64_t id = 0, ascending = 0;
  if (view_ && zpf_view_sort_state(view_, &id, &ascending) == ZPFM_OK)
    return zpf_column_public_property(id);
  ZpfmProp p;
  if (ZPF_CALL(link_, folder_get_prop)(folder_, ZPFM_FOLDER_PROP_SORT_ID, &p, nullptr, 0) != ZPFM_OK ||
      p.kind != ZPFM_KIND_I64) {
    return -1;
  }
  return p.v.i64 >= ZPF_COLUMN_METADATA_SORT_BASE
             ? zpf_column_public_property(p.v.i64 - ZPF_COLUMN_METADATA_SORT_BASE)
             : p.v.i64;
}

bool ZpfFolderModel::sortAscending() const {
  if (!folder_ || !link_) {
    return true;
  }
  int64_t id = 0, ascending = 0;
  if (view_ && zpf_view_sort_state(view_, &id, &ascending) == ZPFM_OK)
    return ascending == ZPFM_SORT_ASC;
  ZpfmProp p;
  if (ZPF_CALL(link_, folder_get_prop)(folder_, ZPFM_FOLDER_PROP_SORT_ASCENDING, &p, nullptr, 0) != ZPFM_OK ||
      p.kind != ZPFM_KIND_BOOL) {
    return true; /* the documented fresh state is ascending */
  }
  return toBool(p.v.i64);
}

bool ZpfFolderModel::sortRaw() const {
  if (!folder_ || !link_) {
    return false;
  }
  int64_t id = 0, ascending = 0;
  if (view_ && zpf_view_sort_state(view_, &id, &ascending) == ZPFM_OK)
    return id >= ZPF_META_RAW_BASE;
  ZpfmProp p;
  if (ZPF_CALL(link_, folder_get_prop)(folder_, ZPFM_FOLDER_PROP_SORT_RAW, &p, nullptr, 0) != ZPFM_OK ||
      p.kind != ZPFM_KIND_BOOL) {
    return false;
  }
  return toBool(p.v.i64);
}

int ZpfFolderModel::sortIndicatorColumn() const {
  const int64_t id = sortId();
  if (!table_ || id < 0) {
    return -1;
  }
  for (int c = 0; c < columns_.size(); c++) {
    if (columns_[c].prop == id) {
      return c;
    }
  }
  return -1; /* a sort id with no column in this provider's table: no indicator, no lie */
}

Qt::SortOrder ZpfFolderModel::sortIndicatorOrder() const {
  return sortAscending() ? Qt::AscendingOrder : Qt::DescendingOrder;
}

QString ZpfFolderModel::folderErrorText(int64_t *result) {
  int64_t read = ZPFM_OK;
  const QString text = messageText(ctx_, &read);
  if (result)
    *result = read;
  return text;
}

QString ZpfFolderModel::messageText(ZpfmCtx *ctx, int64_t *result) {
  *result = ZPFM_OK;
  if (!link_ || !ctx || !ZPF_HAS(link_, last_message)) {
    return QString();
  }
  QByteArray scratch;
  const bool worded = ZPF_HAS(link_, last_message_text);
  return QString::fromUtf8(zpfSizedBytes(
      [&](char *out, int64_t capacity) {
        return worded ? ZPF_CALL(link_, last_message_text)(ctx, zpfTextLookup, &scratch, out, capacity)
                      : ZPF_CALL(link_, last_message)(ctx, out, capacity);
      },
      result));
}

/* ------------------------------------------------------------- table contract */

int ZpfFolderModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : static_cast<int>(num_items_) + (dots_ ? 1 : 0);
}

int ZpfFolderModel::columnCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : (table_ ? columns_.size() : 0);
}

int64_t ZpfFolderModel::itemIndexAt(int row) const {
  row -= dots_ ? 1 : 0;
  if (!folder_ || row < 0 || row >= order_.size()) {
    return -1;
  }
  return order_.at(row);
}

bool ZpfFolderModel::itemIsFolder(int64_t item, int64_t *result) const {
  *result = ZPFM_OK;
  return folder_ && item >= 0 && readValue(item, ZPFM_ITEM_PROP_IS_FOLDER, result).toBool() &&
         *result == ZPFM_OK;
}

int64_t ZpfFolderModel::itemCount(int64_t *result) const {
  int64_t count = 0;
  *result = folder_ ? ZPF_CALL(link_, folder_get_num_items)(folder_, &count) : ZPFM_OK;
  return *result == ZPFM_OK ? count : 0;
}

int ZpfFolderModel::rowOfItem(int64_t item) const {
  if (!folder_) {
    return -1;
  }
  for (int row = 0; row < order_.size(); row++) {
    if (order_.at(row) == item) {
      return row + (dots_ ? 1 : 0);
    }
  }
  return -1;
}

bool ZpfFolderModel::parentFocused() const {
  int64_t focused = 0, selected = 0;
  return dots_ && zpf_display_parent_state(folder_, &focused, &selected) == ZPFM_OK && focused;
}

bool ZpfFolderModel::parentSelected() const {
  int64_t focused = 0, selected = 0;
  return dots_ && zpf_display_parent_state(folder_, &focused, &selected) == ZPFM_OK && selected;
}

int ZpfFolderModel::focusRow() const {
  return parentFocused() ? 0 : rowOfItem(selFocus());
}

bool ZpfFolderModel::rowSelected(int row) const {
  return parentRow(row) ? parentSelected() : selContains(ZPFM_SEL_OS, itemIndexAt(row));
}

// Whether a folder about to be shown has a parent, as hasParent says once it
// is: ".." is shown there with the option on.
bool ZpfFolderModel::parentOf(ZpfmFolder *folder, ZpfRoute *reached, int64_t *failure) {
  *failure = ZPFM_OK;
  if (nativeIdentities()) {
    const int64_t size = zpf_route_text(reached ? reached : route_, ZPF_ROUTE_PARENT, nullptr, 0);
    if (size < 0)
      *failure = size;
    return size > 1;
  }
  ZpfmProp p{};
  return zpf_read_text(propText_, &p, ZPF_CALL(link_, folder_get_prop), folder, ZPFM_FOLDER_PROP_PARENT) ==
             ZPFM_OK &&
         p.kind == ZPFM_KIND_STR && p.v.str && *p.v.str;
}

Qt::ItemFlags ZpfFolderModel::flags(const QModelIndex &index) const {
  if (!index.isValid()) {
    return Qt::NoItemFlags;
  }
  const ZpfColumn *col = columnAt(index.column());
  if (!col || (col->flags & ZPF_COL_FLAG_ABSENT)) {
    /* A reference column the seam cannot fill is dead weight on purpose: no selection, no
     * edit, so no UI can mistake the blank for "this item has no comment". */
    return Qt::NoItemFlags;
  }
  return Qt::ItemIsEnabled | Qt::ItemIsSelectable;
}

#include "../../abi/archive/zpfm_archive.h"
bool ZpfFolderModel::itemComment(int64_t item, QString *text) const {
  const auto n = zpf_archive_get_comment(folder_, item, nullptr, 0);
  if (n < 0)
    return false;
  QByteArray bytes(n + 1, '\0');
  if (zpf_archive_get_comment(folder_, item, bytes.data(), bytes.size()) != n)
    return false;
  *text = QString::fromUtf8(bytes.constData(), n);
  return true;
}

QVariant ZpfFolderModel::readValue(int64_t item_index, int64_t prop, int64_t *result) const {
  ZpfmProp p;
  const int64_t r =
      zpf_read_text(propText_, &p, ZPF_CALL(link_, folder_get_item_prop), folder_, item_index, prop);
  if (result)
    *result = r;
  if (r != ZPFM_OK) {
    if (!result)
      unlistView(r);
    return QVariant();
  }
  switch (p.kind) {
  case ZPFM_KIND_NONE:
    return QVariant();
  case ZPFM_KIND_STR:
    return QVariant::fromValue(QString::fromUtf8(p.v.str ? p.v.str : ""));
  case ZPFM_KIND_BYTES:
    return QVariant::fromValue(
        QByteArray(static_cast<const char *>(p.v.bytes.ptr), static_cast<int>(p.v.bytes.len)));
  case ZPFM_KIND_BOOL:
    return QVariant::fromValue(toBool(p.v.i64));
  default:
    return QVariant::fromValue(static_cast<qulonglong>(p.v.i64));
  }
}

QVariant ZpfFolderModel::data(const QModelIndex &index, int role) const {
  if (!folder_ || !index.isValid() || index.row() >= rowCount()) {
    return QVariant();
  }
  const ZpfColumn *col = columnAt(index.column());
  if (!col) {
    return QVariant();
  }
  if (parentRow(index.row())) {
    // "..": its name and the folder icon in Name, the rest empty
    // (PanelListNotify.cpp); its focus and selection, never a mark.
    const bool name = (col->flags & ZPF_COL_FLAG_NAME) != 0;
    if (role == Qt::DisplayRole && name)
      return QStringLiteral("..");
    if (role == Qt::DecorationRole && name)
      return zpfFileIcon(QStringLiteral(".."), true, false);
    if (role == ItemIndexRole)
      return QVariant::fromValue(qlonglong(-1));
    // In Tree view it stays first, above the tree, with no indicator.
    if ((role == TreeDepthRole || role == TreeFlagsRole) && treeShown_)
      return 0;
    if ((role == SelOsRole || role == SelMarkedRole || role == SelFocusRole) && selAvailable())
      return role == SelOsRole ? parentSelected() : role == SelFocusRole && parentFocused();
    return QVariant();
  }
  const int64_t item = itemIndexAt(index.row());
  if (role == Qt::DecorationRole && (col->flags & ZPF_COL_FLAG_NAME)) {
    const bool dir = readValue(item, ZPFM_ITEM_PROP_IS_FOLDER).toBool();
    int64_t named = ZPFM_OK;
    const QString name = itemName(item, &named);
    if (named != ZPFM_OK) {
      unlistView(named);
      return QVariant();
    }
    return zpfFileIcon(name, dir, options_.real_icons != 0);
  }
  if (role == ItemIndexRole) {
    return QVariant::fromValue(static_cast<qlonglong>(item));
  }
  if (role == TreeDepthRole || role == TreeFlagsRole) {
    ZpfTreeItem shown{};
    if (!treeShown_ || treeItem(item, &shown) != ZPFM_OK)
      return QVariant();
    return role == TreeDepthRole ? int(shown.depth) : int(shown.flags);
  }
  if (role == SelOsRole || role == SelMarkedRole || role == SelFocusRole) {
    /* Row state applies to every column, including absent metadata columns. */
    if (!selAvailable()) {
      return QVariant();
    }
    const int64_t what = (role == SelOsRole) ? ZPFM_SEL_OS : ZPFM_SEL_MARKED;
    const bool on = (role == SelFocusRole) ? (item == selFocus()) : selContains(what, item);
    return on;
  }
  if (role == IsFolderRole) {
    return readValue(item, ZPFM_ITEM_PROP_IS_FOLDER);
  }
  if (role == DeletedRole) {
    const int64_t provider = providerKind();
    if (provider != ZPFM_PROVIDER_ARCHIVE_ROOT && provider != ZPFM_PROVIDER_ARCHIVE_INSIDE)
      return QVariant();
    ZpfmProp prop = {};
    if (ZPF_CALL(link_, folder_get_item_prop)(folder_, item, ZPFM_ITEM_PROP_IS_DELETED, &prop, nullptr, 0) !=
            ZPFM_OK ||
        prop.kind != ZPFM_KIND_BOOL)
      return QVariant();
    return prop.v.i64 == ZPFM_TRUE;
  }
  if (role == PropIdRole) {
    return QVariant::fromValue(static_cast<qlonglong>(col->prop));
  }
  if (col->metadata && metadata_)
    return metadataValue(item, *col, role);
  if (role == GapReasonRole || role == Qt::ToolTipRole) {
    if (col->flags & ZPF_COL_FLAG_ABSENT) {
      return role == GapReasonRole ? QStringLiteral("%1:not-in-abi").arg(QString::fromUtf8(col->gap))
                                   : zpfTr("%1: not available in this engine").arg(zpfTr(col->title));
    }
    return QVariant();
  }

  if (col->flags & ZPF_COL_FLAG_ABSENT) {
    return QVariant(); /* no value source: no cell, stated as a gap, never a blank lie */
  }

  // A value that cannot be read leaves the view unlisted, saying why.
  const QVariant raw = readValue(item, col->prop);
  if (role == ValueRole) {
    return raw;
  }
  if (role != Qt::DisplayRole && role != Qt::EditRole) {
    return QVariant();
  }
  if (!raw.isValid()) {
    return QVariant(); /* ZPFM_KIND_NONE: the reference FM shows nothing here either */
  }
  switch (col->prop) {
  case ZPFM_ITEM_PROP_NAME: {
    // ValueRole/itemName remain the lossless operation identity.
    return shownName(raw.toString());
  }
  case ZPFM_ITEM_PROP_EXT:
    return raw.toString();
  case ZPFM_ITEM_PROP_SIZE:
  case ZPFM_ITEM_PROP_PACKED_SIZE:
    return sizeText(raw.toULongLong());
  case ZPFM_ITEM_PROP_MTIME:
  case ZPFM_ITEM_PROP_CTIME:
  case ZPFM_ITEM_PROP_ATIME:
    return timeText(raw.toULongLong(), 0, 0, options_.time_precision);
  case ZPFM_ITEM_PROP_ATTRS:
  case ZPFM_ITEM_PROP_CRC:
    return hex8(raw.toULongLong());
  case ZPFM_ITEM_PROP_IS_FOLDER:
    return raw.toBool() ? QStringLiteral("1") : QStringLiteral("0");
  default:
    return raw.toString();
  }
}

QVariant ZpfFolderModel::headerData(int section, Qt::Orientation orientation, int role) const {
  const ZpfColumn *col = columnAt(section);
  if (!col || orientation != Qt::Horizontal) {
    return QVariant();
  }
  if (role == Qt::DisplayRole) {
    /* Titles carry no absent-marker decoration: the gap is reported through GapReasonRole
     * and the dead flags, not smuggled into a header label. */
    return columnCaption(*col);
  }
  if (role == Qt::ToolTipRole && (col->flags & ZPF_COL_FLAG_ABSENT)) {
    return zpfTr("%1: not available in this engine").arg(zpfTr(col->title));
  }
  if (role == Qt::SizeHintRole) {
    /* Deliberately unanswered. A QSize(width, 0) here would zero the horizontal header's
     * height (QHeaderView::sizeHint takes the max section height) and make it invisible
     * and unclickable. First-run widths are applied declaratively by ZpfFolderView from
     * column_spec.*, not smuggled through a size hint; vertical sizing is the style's. */
    return QVariant();
  }
  if (role == PropIdRole) {
    return QVariant::fromValue(static_cast<qlonglong>(col->prop));
  }
  return QVariant();
}

/* ------------------------------------------------------------ order mutation */

bool ZpfFolderModel::readVector(ZpfmFolder *folder, QVector<int64_t> *out, int64_t *out_num, QString *error,
                                int64_t *result) {
  // Why the rows could not be read, in *result too (may be null): the
  // engine's words for it unless text says it.
  const auto refuse = [&](int64_t why, const QString &text = {}) {
    if (error)
      *error = text.isEmpty() ? zpfEngineError(why) : text;
    if (result)
      *result = why;
    return false;
  };
  int64_t num = 0;
  const int64_t rn = ZPF_CALL(link_, folder_get_num_items)(folder, &num);
  if (rn != ZPFM_OK || num < 0)
    return refuse(rn != ZPFM_OK ? rn : ZPFM_ERR_INTERNAL);
  // A model holds at most INT_MAX rows: a folder with more is refused.
  if (num > INT_MAX)
    return refuse(ZPFM_ERR_NOT_SUPPORTED,
                  zpfCoreText(zpf_external_text, ZPF_EXTERNAL_TEXT_TOO_MANY, nullptr));
  // The rows shown: in Tree view the shown items, not those hidden in
  // collapsed folders (zpf_display_rows); elsewhere every item.
  int64_t rows = num;
  if (nativeIdentities()) {
    const int64_t rr = zpf_display_rows(folder, &rows);
    if (rr != ZPFM_OK || rows < 0 || rows > num)
      return refuse(rr != ZPFM_OK ? rr : ZPFM_ERR_INTERNAL);
  }
  QVector<int64_t> vec(static_cast<int>(rows));
  for (int64_t pos = 0; pos < rows; pos++) {
    int64_t item = -1;
    const int64_t ro = ZPF_CALL(link_, folder_get_order)(folder, pos, &item);
    if (ro != ZPFM_OK || item < 0 || item >= num)
      return refuse(ro != ZPFM_OK ? ro : ZPFM_ERR_INTERNAL);
    vec[static_cast<int>(pos)] = item;
  }
  *out = vec;
  *out_num = rows;
  return true;
}

/* A pure permutation of the same item set is a layout change, not a reset: views keep their
 * state, and every persistent index is remapped through the item it identifies, so a marked
 * row stays the same file across the sort. A count change is a real reset. */
void ZpfFolderModel::applyVector(const QVector<int64_t> &next, int64_t next_num) {
  const bool same_set = (next_num == num_items_ && next.size() == order_.size());
  if (same_set) {
    // Views/selection models create persistent indexes in this notification.
    // Snapshot only afterwards, or selected range endpoints escape remapping.
    // A sort moves whole rows: the selection model keeps one index per row,
    // not one per cell.
    layoutAboutToBeChanged({}, QAbstractItemModel::VerticalSortHint);
    const QModelIndexList old = persistentIndexList();
    // Each item's new row, found once, by item: in Tree view items hidden in
    // collapsed folders are numbered too, so an item's index can pass the
    // row count. ".." stays row 0, before them.
    const int dots = dots_ ? 1 : 0;
    QHash<int64_t, int> rowOf;
    rowOf.reserve(next.size());
    for (int row = 0; row < next.size(); ++row)
      rowOf.insert(next.at(row), row + dots);
    QModelIndexList updated;
    updated.reserve(old.size());
    for (const QModelIndex &idx : old) {
      const int newPos = idx.row() < dots ? idx.row() : rowOf.value(order_.at(idx.row() - dots), -1);
      updated.append(newPos < 0 ? QModelIndex() : createIndex(newPos, idx.column()));
    }
    order_ = next;
    num_items_ = next_num;
    changePersistentIndexList(old, updated);
    layoutChanged({}, QAbstractItemModel::VerticalSortHint);
    return;
  }
  beginResetModel();
  order_ = next;
  num_items_ = next_num;
  endResetModel();
}

int64_t ZpfFolderModel::propertiesSnapshot(ZpfmProperties **out) const {
  if (!out)
    return ZPFM_ERR_INVALID_ARG;
  *out = nullptr;
  if (!propertiesAvailable())
    return ZPFM_ERR_NOT_SUPPORTED;
  QByteArray scratch;
  return zpf_properties_open_text(folder_, zpfTextLookup, &scratch, out);
}

QString ZpfFolderModel::timeText(quint64 ticks, int64_t precision, int64_t tail, int64_t level) const {
  return formatTime(ticks, precision, tail, level, options_.time_utc != 0);
}

QString ZpfFolderModel::sizeText(quint64 value) {
  char text[32];
  const auto size = zpf_display_size(value, text, sizeof text);
  return size > 0 && size <= int64_t(sizeof text) ? QString::fromLatin1(text) : QString();
}

int64_t ZpfFolderModel::displayStatus(ZpfDisplayStatus *status) const {
  // An injected engine's folder is not the core's: it shows the counts only.
  if (!folder_ || !nativeIdentities())
    return ZPFM_ERR_NOT_SUPPORTED;
  return zpf_display_status(folder_, status);
}

QString ZpfFolderModel::transferInfo(const std::vector<int64_t> &items) const {
  if (!folder_ || !nativeIdentities() || items.empty())
    return {};
  const QByteArray shown = addressText().toUtf8();
  return zpfCoreText([&](ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
    return zpf_transfer_info_text(folder_, items.data(), int64_t(items.size()), shown.constData(), lookup,
                                  user, out, capacity);
  });
}
// View (F3) on disk, as upstream's EditItem (zpf_metadata_scan_operated).
bool ZpfFolderModel::countOperatedFolders(QWidget *parent) {
  // A count already running is the one this View waits for.
  if (counting_)
    return true;
  if (!folder_ || !metadata_ || !nativeIdentities() || providerKind() != ZPFM_PROVIDER_FS || refreshing_)
    return false;
  QProgressDialog progress(zpfFrontendText(ZPF_FRONTEND_TEXT_TOTALS), zpfTr("Cancel"), 0, 0, parent);
  progress.setWindowModality(Qt::ApplicationModal);
  progress.setMinimumDuration(int(ZPF_WAIT_WINDOW_MS));
  // Starts the half second: a bar with no range has no value until one is set.
  progress.setValue(0);
  ZpfmReadCallbacks callbacks{};
  callbacks.struct_size = sizeof(callbacks);
  callbacks.user = &progress;
  callbacks.progress = [](void *opaque, int64_t, int64_t, int64_t, int64_t) -> int64_t {
    auto *window = static_cast<QProgressDialog *>(opaque);
    // Until the window shows, nothing the user does reaches the panels.
    QApplication::processEvents(window->isVisible() ? QEventLoop::AllEvents
                                                    : QEventLoop::ExcludeUserInputEvents);
    return window->wasCanceled() ? 1 : 0;
  };
  int64_t counted = 0, failed = -1;
  refreshing_ = counting_ = true;
  const auto rc = zpf_metadata_scan_operated(folder_, &callbacks, &counted, &failed);
  refreshing_ = counting_ = false;
  progress.reset();
  if (counted && rowCount() && columnCount())
    emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
  // The first folder that could not be counted, by name, with its reason;
  // without the name when that cannot be shown.
  if (rc != ZPFM_OK && rc != ZPFM_ERR_ABORTED) {
    int64_t named = ZPFM_OK;
    QString name = failed >= 0 ? itemName(failed, &named) : QString();
    if (failed >= 0 && named == ZPFM_OK)
      name = shownName(name, &named);
    zpfWarning(
        parent, zpfFrontendText(ZPF_FRONTEND_TEXT_APP_TITLE),
        zpfFrontendText(ZPF_FRONTEND_TEXT_TOTALS_FAILED,
                        (failed >= 0 && named == ZPFM_OK ? name + ": " : QString()) + zpfEngineError(rc)));
  }
  return counted || rc != ZPFM_OK;
}
