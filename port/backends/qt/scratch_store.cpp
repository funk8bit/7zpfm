// The managed scratch store of the core (zpfm_scratch.h) and Delete
// Temporary Files, for the Qt frontend.
#include "os_names.h"
#include "scratch_store.h"
#include "localisation.h"
#include "engine_error.h"
#include "hover_select.h"
#include "plain_message.h"
#include "../../core/os/fatal_exit.hpp"
#include <algorithm>
#include <QContextMenuEvent>
#include <QFileInfo>
#include <QGuiApplication>
#include <QItemSelection>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QTableWidget>
#include <QMenu>
#include <QLineEdit>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QComboBox>
#include <QFile>
#include <QMessageBox>
#include <QPushButton>
#include <QCoreApplication>
#include <QDir>
#include <climits>
#include <memory>
#include <mutex>

namespace {
// The core's words for a failure, or the result's own when it gave none
// (out of memory).
QString failure(const ZpfMessage &said) {
  return !said.text.isEmpty() ? said.text : zpfEngineError(said.result);
}
// This process's session: opened on first use, and kept once it has opened.
// A failure is not kept: the next use tries again. One that broke while
// 7zpfm runs (its folder removed by a cache cleaner) is replaced when it is
// given as broken; it stays open, as its items are discarded through it.
// Leases last until the process ends, past static destruction, as exports
// outlive it. fresh says the session was opened by this call; a failure's
// result goes to failed.
ZpfScratch *session(QString *error, int64_t *failed, ZpfScratch *broken = nullptr, bool *fresh = nullptr) {
  static std::mutex mutex;
  static ZpfScratch *open = nullptr;
  std::lock_guard<std::mutex> lock(mutex);
  if (fresh)
    *fresh = false;
  if (open && open != broken)
    return open;
  QByteArray scratch;
  const auto base = zpfScratchBase().toUtf8();
  ZpfScratch *made = nullptr;
  const auto opened = zpfWithMessage([&](char *message, int64_t capacity) {
    return zpf_scratch_open(base.constData(), zpfScratchLeaf, &made, zpfTextLookup, &scratch, message,
                            capacity);
  });
  if (opened.result != ZPFM_OK) {
    *error = failure(opened);
    *failed = opened.result;
    return nullptr;
  }
  // The broken session replaced stays open for its items, and reachable to
  // the end, as the open one: a hold, not a leak.
  if (open) {
    static auto *const replaced = new std::vector<ZpfScratch *>;
    replaced->push_back(open);
  }
  open = made;
  if (fresh)
    *fresh = true;
  return open;
}
// Without Full row select only the Name cell shows the selection, as
// upstream's list (and the panels', ZpfRowDelegate).
class NameSelection final : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;
  void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override {
    QStyledItemDelegate::initStyleOption(option, index);
    if (index.column() != int(ZPF_SCRATCH_COL_NAME))
      option->state &= ~(QStyle::State_Selected | QStyle::State_HasFocus);
  }
};
} // namespace
// QStandardPaths' CacheLocation (XDG_CACHE_HOME when it is absolute, else
// the home folder's .cache, then the organization and the application), its
// variables read as text (os_names.h): Qt reads them with U+FFFD for each
// byte that is not UTF-8, which would name another folder.
QString zpfScratchBase() {
  QString base = zpfEnvironment("XDG_CACHE_HOME");
  if (!base.startsWith('/')) {
    const QString home = zpfEnvironment("HOME");
    base = QDir::cleanPath(home.isEmpty() ? QStringLiteral("/") : home) + QStringLiteral("/.cache");
  }
  if (const QString organization = QCoreApplication::organizationName(); !organization.isEmpty())
    base += '/' + organization;
  if (const QString application = QCoreApplication::applicationName(); !application.isEmpty())
    base += '/' + application;
  return base;
}
QString zpfScratchRoot() {
  return zpfScratchBase() + '/' + zpfScratchLeaf;
}
ZpfScratchItem::ZpfScratchItem(int64_t category) {
  bool fresh = false;
  session_ = session(&error_, &result_, nullptr, &fresh);
  while (session_) {
    QByteArray scratch;
    // The whole path, as the store's contract bounds it (zpfm_scratch.h).
    char path[PATH_MAX + 1] = {};
    const auto made = zpfWithMessage([&](char *message, int64_t capacity) {
      return zpf_scratch_item(session_, category, path, sizeof path, zpfTextLookup, &scratch, message,
                              capacity);
    });
    if (made.result == ZPFM_OK) {
      path_ = QString::fromUtf8(path);
      result_ = ZPFM_OK;
      return;
    }
    error_ = failure(made);
    result_ = made.result;
    // A kept session shown broken (its store or folder removed or replaced
    // while 7zpfm runs) is replaced once; any other failure keeps its reason.
    if (fresh || (made.result != ZPFM_ERR_NOT_FOUND && made.result != ZPFM_ERR_CHANGED))
      break;
    session_ = session(&error_, &result_, session_, &fresh);
  }
  // The session and the item's path are small bookkeeping: out of memory
  // making either ends 7zpfm (core/os/fatal_exit.hpp), for every caller.
  if (result_ == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
}
ZpfScratchItem::~ZpfScratchItem() {
  if (autoRemove_)
    remove();
}
bool ZpfScratchItem::remove() {
  if (path_.isEmpty())
    return true;
  QByteArray scratch;
  const auto path = path_.toUtf8();
  const auto discarded = zpfWithMessage([&](char *message, int64_t capacity) {
    return zpf_scratch_discard(session_, path.constData(), zpfTextLookup, &scratch, message, capacity);
  });
  if (discarded.result != ZPFM_OK) {
    error_ = failure(discarded);
    result_ = discarded.result;
    return false;
  }
  path_.clear();
  return true;
}
ZpfTempDirDialog::ZpfTempDirDialog(const QString &root, const ZpfPanelOptions &options,
                                   ZpfOpenOutside openOutside, ZpfShowInPanel panel, QWidget *parent)
    : QDialog(parent), root_(root), openOutside_(std::move(openOutside)), panel_(std::move(panel)) {
  setObjectName("ZpfTempDirDialog");
  flags_ = (options.show_dots ? ZPF_SCRATCH_LIST_DOTS : 0) | (options.time_utc ? ZPF_SCRATCH_LIST_UTC : 0);
  fullRow_ = options.full_row != 0;
  singleClick_ = options.single_click != 0;
  zpfSetWindowTitle(this, text(ZPF_SCRATCH_TEXT_TITLE));
  auto *layout = new QVBoxLayout(this);
  auto *top = new QHBoxLayout;
  delete_ = new QPushButton(text(ZPF_SCRATCH_TEXT_DELETE));
  delete_->setObjectName("delete");
  refresh_ = new QPushButton(zpfTr("&Refresh"));
  refresh_->setObjectName("refresh");
  top->addWidget(delete_);
  top->addWidget(refresh_);
  top->addStretch();
  layout->addLayout(top);
  auto *path = new QHBoxLayout;
  parent_ = new QPushButton("<--");
  parent_->setObjectName("parent");
  folder_ = new QLineEdit;
  folder_->setObjectName("folder");
  folder_->setReadOnly(true);
  path->addWidget(parent_);
  path->addWidget(folder_, 1);
  layout->addLayout(path);
  table_ = new QTableWidget(0, int(ZPF_SCRATCH_COLUMNS));
  table_->setObjectName("list");
  QStringList headers;
  for (int64_t c = 0; c < ZPF_SCRATCH_COLUMNS; ++c)
    headers << zpfCoreText(zpf_scratch_list_header, c);
  table_->setHorizontalHeaderLabels(headers);
  table_->verticalHeader()->hide();
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  table_->setShowGrid(options.show_grid != 0);
  table_->setWordWrap(false);
  if (!fullRow_)
    table_->setItemDelegate(new NameSelection(table_));
  table_->installEventFilter(this);
  table_->viewport()->installEventFilter(this);
  if (singleClick_)
    ZpfHoverSelect::rows(table_, fullRow_ ? -1 : int(ZPF_SCRATCH_COL_NAME));
  layout->addWidget(table_, 1);
  filter_ = new QComboBox;
  filter_->setObjectName("filter");
  filter_->addItem(text(ZPF_SCRATCH_TEXT_FILTER));
  filter_->setEnabled(false);
  layout->addWidget(filter_);
  auto *bottom = new QHBoxLayout;
  help_ = new QPushButton(zpfTr("&Help"));
  help_->setObjectName("help");
  close_ = new QPushButton(zpfTr("Close"));
  close_->setObjectName("close");
  bottom->addStretch();
  bottom->addWidget(help_);
  bottom->addWidget(close_);
  layout->addLayout(bottom);
  // As upstream's: no default button; a button gives the focus back to the list.
  for (auto *button : {delete_, refresh_, parent_, help_, close_}) {
    button->setAutoDefault(false);
    button->setDefault(false);
  }
  connect(delete_, &QPushButton::clicked, this, [this] { deleteSelected(); });
  connect(refresh_, &QPushButton::clicked, this, [this] { refresh(); });
  connect(parent_, &QPushButton::clicked, this, [this] { goUp(); });
  connect(help_, &QPushButton::clicked, this, [this] { zpfShowHelp(this, "temp"); });
  connect(close_, &QPushButton::clicked, this, &QDialog::reject);
  for (auto *button : {delete_, refresh_, parent_, help_})
    connect(button, &QPushButton::clicked, table_, [this] { table_->setFocus(); });
  connect(table_->horizontalHeader(), &QHeaderView::sectionClicked, this, [this](int c) { sort(c); });
  connect(table_, &QTableWidget::cellDoubleClicked, this,
          [this] { activate(QGuiApplication::keyboardModifiers()); });
  resize(820, 520);
  // The list has the focus, its keys working at once.
  table_->setFocus();
}
ZpfTempDirDialog::~ZpfTempDirDialog() {
  zpf_scratch_list_close(list_);
}
QString ZpfTempDirDialog::text(int64_t what) const {
  return zpfCoreText(zpf_scratch_list_text, list_, what);
}
// The core's failure, or the result's own words when it gave none (out of
// memory).
QString ZpfTempDirDialog::failed(int64_t result) const {
  const QString said = text(ZPF_SCRATCH_TEXT_FAILURE);
  return said.isEmpty() ? zpfEngineError(result) : said;
}
QByteArray ZpfTempDirDialog::relative() const {
  return list_ ? zpfCoreBytes(zpf_scratch_list_text, list_, ZPF_SCRATCH_TEXT_RELATIVE) : QByteArray();
}
// A row's name as the core has it, to find it again.
QByteArray ZpfTempDirDialog::rowKey(int row) const {
  return zpfCoreBytes(zpf_scratch_list_cell, list_, int64_t(row), ZPF_SCRATCH_COL_NAME);
}
QString ZpfTempDirDialog::rowName(int row) const {
  const auto *item = table_->item(row, int(ZPF_SCRATCH_COL_NAME));
  return item ? item->text() : QString();
}
// A box over the list, or over its window while the list is not shown.
void ZpfTempDirDialog::say(const QString &message) {
  zpfWarning(isVisible() ? this : parentWidget(), text(ZPF_SCRATCH_TEXT_TITLE), message);
}
bool ZpfTempDirDialog::reload(const QByteArray &relative, const QList<QByteArray> &select,
                              const QByteArray &focus) {
  QByteArray scratch;
  const auto base = (QFileInfo(root_).path()).toUtf8(), leaf = (QFileInfo(root_).fileName()).toUtf8();
  ZpfScratchList *next = nullptr;
  const auto r = zpfWithMessage([&](char *message, int64_t capacity) {
    return zpf_scratch_list_open(base.constData(), leaf.constData(), relative.constData(), column_,
                                 descending_ ? 1 : 0, flags_, &next, zpfTextLookup, &scratch, message,
                                 capacity);
  });
  if (r.result != ZPFM_OK) {
    say(failure(r));
    return false;
  }
  // The rows selected and the one focused (zpf_scratch_list_focus).
  std::vector<const char *> names;
  for (const auto &name : select)
    names.push_back(name.constData());
  std::vector<int64_t> picked(size_t(zpf_scratch_list_count(next)));
  int64_t focused = -1;
  const int64_t selected =
      zpf_scratch_list_focus(next, names.data(), int64_t(names.size()),
                             focus.isEmpty() ? nullptr : focus.constData(), picked.data(), &focused);
  if (selected < 0) {
    zpf_scratch_list_close(next);
    say(zpfEngineError(selected));
    return false;
  }
  zpf_scratch_list_close(list_);
  list_ = next;
  const int rows = int(zpf_scratch_list_count(list_));
  table_->clearContents();
  table_->setRowCount(rows);
  for (int row = 0; row < rows; ++row)
    for (int64_t c = 0; c < ZPF_SCRATCH_COLUMNS; ++c) {
      auto *item = new QTableWidgetItem(zpfCoreText(zpf_scratch_list_cell, list_, int64_t(row), c));
      if (c == ZPF_SCRATCH_COL_SIZE || c == ZPF_SCRATCH_COL_FILES || c == ZPF_SCRATCH_COL_FOLDERS)
        item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
      table_->setItem(row, int(c), item);
    }
  table_->resizeColumnsToContents();
  // The selection made in runs.
  QItemSelection chosen;
  for (int64_t i = 0, first = 0; i < selected; ++i)
    if (i + 1 == selected || picked[size_t(i) + 1] != picked[size_t(i)] + 1) {
      chosen.append(
          QItemSelectionRange(table_->model()->index(int(picked[size_t(first)]), 0),
                              table_->model()->index(int(picked[size_t(i)]), int(ZPF_SCRATCH_COLUMNS) - 1)));
      first = i + 1;
    }
  table_->selectionModel()->select(chosen, QItemSelectionModel::ClearAndSelect);
  if (focused >= 0) {
    table_->selectionModel()->setCurrentIndex(table_->model()->index(int(focused), 0),
                                              QItemSelectionModel::NoUpdate);
    table_->scrollTo(table_->model()->index(int(focused), 0));
  }
  folder_->setText(text(ZPF_SCRATCH_TEXT_FOLDER));
  parent_->setEnabled(!relative.isEmpty());
  return true;
}
std::vector<int64_t> ZpfTempDirDialog::operated() const {
  std::vector<int64_t> rows;
  for (const auto &index : table_->selectionModel()->selectedRows())
    if (!(zpf_scratch_list_row(list_, index.row()) & ZPF_SCRATCH_ROW_PARENT))
      rows.push_back(index.row());
  std::sort(rows.begin(), rows.end());
  return rows;
}
// As upstream's: a click on the same column turns the order round; the
// folder is read again.
void ZpfTempDirDialog::sort(int64_t column) {
  descending_ = zpf_scratch_list_sort_next(column_, descending_ ? 1 : 0, column) != 0;
  column_ = column;
  refresh();
}
void ZpfTempDirDialog::refresh() {
  QList<QByteArray> names;
  if (list_)
    for (const auto &index : table_->selectionModel()->selectedRows())
      names << rowKey(index.row());
  reload(relative(), names, list_ && table_->currentRow() >= 0 ? rowKey(table_->currentRow()) : QByteArray());
}
void ZpfTempDirDialog::goUp() {
  if (!list_ || relative().isEmpty())
    return;
  const QByteArray left = zpfCoreBytes(zpf_scratch_list_text, list_, ZPF_SCRATCH_TEXT_LEFT);
  reload(zpfCoreBytes(zpf_scratch_list_text, list_, ZPF_SCRATCH_TEXT_PARENT), {left}, left);
}
// Enter, a double click, or with Single-click one click, on one row.
void ZpfTempDirDialog::activate(Qt::KeyboardModifiers modifiers) {
  const auto selected = table_->selectionModel()->selectedRows();
  if (!list_ || selected.size() != 1)
    return;
  const int row = selected.first().row();
  const int64_t kind = zpf_scratch_list_row(list_, row);
  if (kind & ZPF_SCRATCH_ROW_PARENT)
    return goUp();
  if (modifiers & Qt::AltModifier)
    return showProperties();
  if (kind & ZPF_SCRATCH_ROW_LINK)
    return say(text(ZPF_SCRATCH_TEXT_LINK));
  // As upstream's: Shift alone opens a folder outside.
  if ((kind & ZPF_SCRATCH_ROW_FOLDER) &&
      (!(modifiers & Qt::ShiftModifier) || (modifiers & Qt::ControlModifier))) {
    reload(zpfCoreBytes([](const ZpfScratchList *l, int64_t r, ZpfTextLookup, void *, char *out,
                           int64_t cap) { return zpf_scratch_list_path(l, r, 0, out, cap); },
                        list_, int64_t(row)));
    return;
  }
  openOutside();
}
// Delete, as upstream's: the question (No the default, as every Delete
// question here), then for mail attachments or recovery copies the second
// confirmation; a protected row refuses it all before.
void ZpfTempDirDialog::deleteSelected() {
  if (!list_)
    return;
  const auto rows = operated();
  const int64_t asked = zpf_scratch_list_check(list_, rows.data(), int64_t(rows.size()));
  if (asked < 0)
    return say(failed(asked));
  if (asked == 0)
    return;
  const auto question = [&](int64_t part) {
    return zpfCoreText(
        [&](int64_t p, ZpfTextLookup lookup, void *user, char *out, int64_t cap) {
          return zpf_scratch_list_question(list_, rows.data(), int64_t(rows.size()), p, lookup, user, out,
                                           cap);
        },
        part);
  };
  // One row's question holds its Properties, whose count, sized by the
  // folder's entries, can run out of memory: said as any failure, and 7zpfm
  // goes on.
  int64_t read = ZPFM_OK;
  QByteArray scratch;
  const QString body = QString::fromUtf8(zpfSizedBytes(
      [&](char *out, int64_t cap) {
        return zpf_scratch_list_question(list_, rows.data(), int64_t(rows.size()), 1, zpfTextLookup, &scratch,
                                         out, cap);
      },
      &read));
  if (body.isEmpty()) {
    say(failed(read));
    return refresh();
  }
  QMessageBox ask(QMessageBox::Question, zpfWindowTitle(question(0)), body,
                  QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, this);
  ask.setTextFormat(Qt::PlainText);
  zpfBoxText(ask);
  ask.setDefaultButton(QMessageBox::No);
  if (ask.exec() != QMessageBox::Yes)
    return;
  if (asked == ZPF_SCRATCH_ASK_KEPT) {
    // No words, no second confirmation: nothing is deleted.
    const QString warning = question(2);
    if (warning.isEmpty())
      return say(text(ZPF_SCRATCH_TEXT_FAILURE));
    QMessageBox confirm(QMessageBox::Warning, zpfWindowTitle(text(ZPF_SCRATCH_TEXT_TITLE)), warning,
                        QMessageBox::Cancel, this);
    confirm.setTextFormat(Qt::PlainText);
    zpfBoxText(confirm);
    auto *remove = confirm.addButton(text(ZPF_SCRATCH_TEXT_DELETE), QMessageBox::AcceptRole);
    confirm.setDefaultButton(QMessageBox::Cancel);
    confirm.exec();
    if (confirm.clickedButton() != remove)
      return;
  }
  // As upstream's: the first failure with its path, the list as it was;
  // done, the list read again keeping the names and the focus, the first
  // row focused alone when they have gone.
  const int64_t removed =
      zpf_scratch_list_delete(list_, rows.data(), int64_t(rows.size()), zpfTextLookup, &scratch);
  if (removed != ZPFM_OK)
    return say(failed(removed));
  refresh();
}
void ZpfTempDirDialog::showProperties() {
  const auto rows = operated();
  if (!list_ || rows.size() != 1)
    return;
  // Its count, sized by the folder's entries, can run out of memory: said
  // as any failure, and 7zpfm goes on.
  int64_t read = ZPFM_OK;
  QByteArray scratch;
  const QString props = QString::fromUtf8(zpfSizedBytes(
      [&](char *out, int64_t cap) {
        return zpf_scratch_list_properties(list_, rows[0], zpfTextLookup, &scratch, out, cap);
      },
      &read));
  if (props.isEmpty()) {
    // ZPF: upstream shows an empty Properties box for an item that has gone
    say(failed(read));
    return refresh();
  }
  QMessageBox box(QMessageBox::NoIcon, zpfWindowTitle(zpfTr("Properties")), props, QMessageBox::Ok, this);
  box.setObjectName("ZpfTempDirProperties");
  box.setTextFormat(Qt::PlainText);
  zpfBoxText(box);
  box.exec();
}
// The selected item, or with none the folder listed; a link is refused.
static QString chosenPath(const ZpfScratchList *list, const std::vector<int64_t> &rows, QString folder) {
  if (rows.size() == 1)
    return zpfCoreText([](const ZpfScratchList *l, int64_t r, ZpfTextLookup, void *, char *out,
                          int64_t cap) { return zpf_scratch_list_path(l, r, 1, out, cap); },
                       list, rows[0]);
  folder.chop(1);
  return folder;
}
void ZpfTempDirDialog::openOutside() {
  const auto rows = operated();
  if (!list_)
    return;
  if (rows.size() == 1 && (zpf_scratch_list_row(list_, rows[0]) & ZPF_SCRATCH_ROW_LINK))
    return say(text(ZPF_SCRATCH_TEXT_LINK));
  if (openOutside_)
    openOutside_(this, chosenPath(list_, rows, text(ZPF_SCRATCH_TEXT_FOLDER)));
}
// Open Outside : 7-Zip: the list closes and the panel opens the item
// (DIVERGENCES.md: 7zFM starts a new window).
void ZpfTempDirDialog::openInPanel() {
  const auto rows = operated();
  if (!list_)
    return;
  if (rows.size() == 1 && (zpf_scratch_list_row(list_, rows[0]) & ZPF_SCRATCH_ROW_LINK))
    return say(text(ZPF_SCRATCH_TEXT_LINK));
  const QString path = chosenPath(list_, rows, text(ZPF_SCRATCH_TEXT_FOLDER));
  accept();
  if (panel_)
    panel_(path);
}
// As upstream's: one row selected: Delete, then Open Outside, Open Outside
// : 7-Zip and Properties; none: those three, Properties unavailable;
// several: Delete alone. A link's commands are refused, Delete aside.
void ZpfTempDirDialog::contextMenu(const QPoint &global) {
  const auto count = operated().size();
  QMenu menu(this);
  if (count >= 1)
    menu.addAction(text(ZPF_SCRATCH_TEXT_DELETE) + "\tDelete", this, [this] { deleteSelected(); });
  if (count <= 1) {
    if (count == 1)
      menu.addSeparator();
    QString outside = zpfTr("Open O&utside");
    outside.remove('&');
    menu.addAction(outside + "\tShift+Enter", this, [this] { openOutside(); });
    menu.addAction(outside + " : " + QStringLiteral("7-Zip"), this, [this] { openInPanel(); });
    menu.addSeparator();
    QString properties = zpfTr("Properties");
    menu.addAction(properties + "\tAlt+Enter", this,
                   [this] {
                     const auto rows = operated();
                     if (rows.size() == 1 && (zpf_scratch_list_row(list_, rows[0]) & ZPF_SCRATCH_ROW_LINK))
                       return say(text(ZPF_SCRATCH_TEXT_LINK));
                     showProperties();
                   })
        ->setEnabled(count == 1);
  }
  menu.exec(global);
}
bool ZpfTempDirDialog::eventFilter(QObject *watched, QEvent *event) {
  if (watched == table_ && event->type() == QEvent::KeyPress) {
    auto *key = static_cast<QKeyEvent *>(event);
    const auto modifiers = key->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier);
    switch (key->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
      activate(modifiers);
      return true;
    case Qt::Key_Backspace:
      goUp();
      return true;
    case Qt::Key_Delete:
      deleteSelected();
      return true;
    case Qt::Key_R:
      if (modifiers == Qt::ControlModifier) {
        refresh();
        return true;
      }
      break;
    case Qt::Key_F3:
    case Qt::Key_F5:
    case Qt::Key_F6:
      if (modifiers == Qt::ControlModifier) {
        sort(key->key() == Qt::Key_F3   ? ZPF_SCRATCH_COL_NAME
             : key->key() == Qt::Key_F5 ? ZPF_SCRATCH_COL_MODIFIED
                                        : ZPF_SCRATCH_COL_SIZE);
        return true;
      }
      break;
    default:
      break;
    }
  }
  // As upstream's: from the keyboard on the selection as it is, nothing
  // without a focused row; a click has made its row the selection.
  if ((watched == table_ || watched == table_->viewport()) && event->type() == QEvent::ContextMenu) {
    auto *request = static_cast<QContextMenuEvent *>(event);
    if (request->reason() != QContextMenuEvent::Keyboard)
      contextMenu(request->globalPos());
    else if (table_->currentIndex().isValid())
      contextMenu(table_->viewport()->mapToGlobal(table_->visualRect(table_->currentIndex()).center()));
    return true;
  }
  if (watched != table_->viewport())
    return QDialog::eventFilter(watched, event);
  const auto type = event->type();
  if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonDblClick &&
      type != QEvent::MouseButtonRelease)
    return QDialog::eventFilter(watched, event);
  auto *mouse = static_cast<QMouseEvent *>(event);
  const QPoint at = mouse->position().toPoint();
  const QModelIndex index = table_->indexAt(at);
  // Without Full row select only the Name cell takes a row, as upstream's
  // list; elsewhere is a click on the list's empty space.
  if (!fullRow_ && index.isValid() && index.column() != int(ZPF_SCRATCH_COL_NAME) &&
      type != QEvent::MouseButtonRelease &&
      (mouse->button() == Qt::LeftButton || mouse->button() == Qt::RightButton)) {
    if (type == QEvent::MouseButtonPress)
      table_->clearSelection();
    return true;
  }
  if (!singleClick_)
    return QDialog::eventFilter(watched, event);
  // Single-click, as the panels: a release over the row pressed, not moved,
  // opens it; a second click is ignored, the first having opened a folder.
  if (type == QEvent::MouseButtonDblClick) {
    pressedRow_ = -1;
    return true;
  }
  if (mouse->button() != Qt::LeftButton)
    return QDialog::eventFilter(watched, event);
  if (type == QEvent::MouseButtonPress) {
    pressedRow_ = index.row();
    pressedAt_ = at;
    return QDialog::eventFilter(watched, event);
  }
  const int row = pressedRow_;
  pressedRow_ = -1;
  const auto modifiers = mouse->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier);
  if (row >= 0 && index.row() == row && (at - pressedAt_).manhattanLength() < 4 &&
      (modifiers == Qt::NoModifier || modifiers == Qt::AltModifier))
    QTimer::singleShot(0, this, [this, modifiers] { activate(modifiers); });
  return QDialog::eventFilter(watched, event);
}
void zpfCacheDialog(QWidget *parent, const ZpfPanelOptions &options, ZpfOpenOutside openOutside,
                    ZpfShowInPanel panel) {
  ZpfTempDirDialog dialog(zpfScratchRoot(), options, std::move(openOutside), std::move(panel), parent);
  // A store that cannot be listed is said, and the list does not open
  // (DIVERGENCES.md).
  if (!dialog.reload({}))
    return;
  dialog.exec();
}
