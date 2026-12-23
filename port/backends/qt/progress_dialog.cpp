#include "../../abi/archive/zpfm_compression_progress.h"
#include "engine_error.h"
#include "plain_message.h"
#include "localisation.h"
#include "limit_spin.h"
#include "progress_dialog.h"
#include "desktop_integration.h"
#include "worker_thread.h"
#include "../../abi/display/zpfm_taskbar.h"
#include "../../core/os/fatal_exit.hpp"
#include <QLabel>
#include <QPushButton>
#include <QProgressBar>
#include <QTableWidget>
#include <QHeaderView>
#include <QVBoxLayout>
#include <QGridLayout>
#include <QMessageBox>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QRadioButton>
#include <QSpinBox>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QFontMetrics>
#include <QResizeEvent>
#include <QKeyEvent>
#include <QTextDocument>
#include <algorithm>
#include <vector>
namespace {
[[maybe_unused]] const char *const progressLabelSources[] = {
    QT_TRANSLATE_NOOP("7zpfm", "Elapsed time:"),
    QT_TRANSLATE_NOOP("7zpfm", "Remaining time:"),
    QT_TRANSLATE_NOOP("7zpfm", "Files:"),
    QT_TRANSLATE_NOOP("7zpfm", "Errors:"),
    QT_TRANSLATE_NOOP("7zpfm", "Total size:"),
    QT_TRANSLATE_NOOP("7zpfm", "Speed:"),
    QT_TRANSLATE_NOOP("7zpfm", "Processed:"),
    QT_TRANSLATE_NOOP("7zpfm", "Compressed size:"),
    QT_TRANSLATE_NOOP("7zpfm", "Compression ratio:")};
// Each line of text shortened in its middle to width, as upstream's
// ReduceString shortens the status and the item's two lines.
QString fitted(const QString &text, const QFontMetrics &metrics, int width) {
  QStringList lines = text.split('\n');
  for (auto &line : lines)
    line = metrics.elidedText(line, Qt::ElideMiddle, std::max(width, 1));
  return lines.join('\n');
}
// Upstream's Ctrl+C and Ctrl+Insert on the message list (ProgressDialog2.cpp
// OnNotify): the view takes its own Copy key (the current cell) before any
// shortcut, so the keys are taken on the list itself.
class CopyKeys : public QObject {
public:
  CopyKeys(QAction *copy, QObject *parent) : QObject(parent), copy_(copy) {}
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (event->type() == QEvent::KeyPress) {
      auto *key = static_cast<QKeyEvent *>(event);
      if (key->matches(QKeySequence::Copy) ||
          (key->key() == Qt::Key_Insert && key->modifiers() == Qt::ControlModifier)) {
        copy_->trigger();
        return true;
      }
    }
    return QObject::eventFilter(watched, event);
  }

private:
  QAction *copy_;
};
// A two-column list whose rows show whole, as upstream's message list
// (ProgressDialog2.cpp) and ListViewDialog (SetColumnWidthAuto) and GTK's:
// the second column as wide as its widest text, or as the list where that is
// wider, the list scrolling sideways past it. Each row is measured once, as
// it comes (fit).
class ZpfWholeRows : public QTableWidget {
public:
  using QTableWidget::QTableWidget;
  void fit(int from) {
    for (int row = from; row < rowCount(); ++row)
      widest_ = std::max(widest_, sizeHintForIndex(model()->index(row, 1)).width());
    spread();
  }

protected:
  // The list's own size and its viewport's (a scroll bar shown or hidden).
  void resizeEvent(QResizeEvent *event) override {
    QTableWidget::resizeEvent(event);
    spread();
  }

private:
  void spread() { setColumnWidth(1, std::max(widest_, viewport()->width() - columnWidth(0))); }
  int widest_ = 0;
};
ZpfWholeRows *table(QWidget *parent, bool header) {
  auto *t = new ZpfWholeRows(0, 2, parent);
  t->setObjectName("messages");
  t->setHorizontalHeaderLabels({"", zpfTr("Message")});
  t->horizontalHeader()->setVisible(header);
  t->verticalHeader()->hide();
  t->setEditTriggers(QAbstractItemView::NoEditTriggers);
  t->setSelectionBehavior(QAbstractItemView::SelectRows);
  t->setSortingEnabled(false);
  t->setWordWrap(false);
  return t;
}
// t is table()'s.
void populate(QTableWidget *t, const zpf_progress *m, bool standalone) {
  zpf_progress_info info{};
  zpf_progress_get(m, &info);
  const int before = t->rowCount();
  while (t->rowCount() < info.messages) {
    int row = t->rowCount();
    t->insertRow(row);
    // The progress window numbers each message once, on its first row, as
    // upstream's does; the messages dialog numbers its rows.
    const int64_t number = standalone ? row : zpf_progress_message_number(m, row);
    t->setItem(row, 0, new QTableWidgetItem(standalone || number > 0 ? QString::number(number) : QString()));
    t->setItem(row, 1, new QTableWidgetItem(QString::fromUtf8(zpf_progress_message(m, row))));
  }
  // The number column is measured again only when its numbers gain a digit:
  // a measurement samples up to 1,000 rows, too much for every message.
  const int rows = t->rowCount();
  if (rows != before && (before == 0 || QString::number(rows).size() != QString::number(before).size()))
    t->resizeColumnToContents(0);
  if (rows != before)
    static_cast<ZpfWholeRows *>(t)->fit(before);
}
QLabel *plain(QWidget *parent) {
  auto *l = new QLabel(parent);
  l->setTextFormat(Qt::PlainText);
  return l;
}
} // namespace
ZpfMessagesDialog::ZpfMessagesDialog(const zpf_progress *m, QWidget *parent) : QDialog(parent) {
  zpfSetWindowTitle(this, zpfTr("7-Zip: Diagnostic messages"));
  setModal(true);
  auto *l = new QVBoxLayout(this);
  auto *t = table(this, true);
  populate(t, m, true);
  l->addWidget(t);
  auto *b = new QPushButton(zpfTr("&Close"), this);
  b->setObjectName("close");
  b->setDefault(true);
  auto *row = new QHBoxLayout;
  row->addStretch();
  row->addWidget(b);
  l->addLayout(row);
  connect(b, &QPushButton::clicked, this, &QDialog::accept);
  resize(680, 285);
}
void zpfShowDragMessages(QWidget *parent, const QStringList &rows) {
  if (rows.isEmpty())
    return;
  zpf_progress *model = nullptr;
  if (zpf_progress_open(ZPF_PROGRESS_ABI_VERSION, &model)) {
    zpfWarning(parent, zpfTr("7-Zip: Diagnostic messages"), zpfEngineError(ZPFM_ERR_NO_MEM));
    return;
  }
  for (const auto &row : rows) {
    // A row out of memory, the model's or the window's own copy of it, is
    // said and nothing listed, not 7zpfm's end.
    int added = -2;
    try {
      added = zpf_progress_message_add(model, row.toUtf8().constData());
    } catch (const std::bad_alloc &) {
    }
    if (added == -2) {
      zpf_progress_close(model);
      zpfWarning(parent, zpfTr("7-Zip: Diagnostic messages"), zpfEngineError(ZPFM_ERR_NO_MEM));
      return;
    }
  }
  {
    ZpfMessagesDialog messages(model, parent);
    messages.setObjectName("ZpfDragMessages");
    messages.exec();
  }
  zpf_progress_close(model);
}
ZpfProgressDialog::ZpfProgressDialog(const QString &title, QWidget *parent)
    : QDialog(parent), operation(title) {
  if (zpf_progress_open(ZPF_PROGRESS_ABI_VERSION, &state))
    state = nullptr;
  // The taskbar shows the newest operation; when this one ends the one
  // before shows again (zpfm_taskbar.h). The scheduling job and the lease
  // are small and have to be had: without either 7zpfm ends (fatal_exit.hpp),
  // where the operation would run unscheduled or unshown.
  if (zpf_schedule_open(1, &scheduling) || (taskbar = zpf_taskbar_lease()) <= 0)
    zpf::out_of_memory_exit();
  setModal(true);
  auto *l = new QVBoxLayout(this);
  auto *grid = new QGridLayout;
  grid->setObjectName("statistics");
  for (int i = 0; i < ZPF_P_FIELD_COUNT; ++i) {
    int row = i < 5 ? i : i - 5, col = i < 5 ? 0 : 2;
    auto *label = labels[i] = plain(this);
    label->setObjectName(QString("label%1").arg(i));
    label->setText(zpfTr(zpf_progress_label(i)));
    values[i] = plain(this);
    values[i]->setLayoutDirection(Qt::LeftToRight);
    values[i]->setObjectName(QString("value%1").arg(i));
    values[i]->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto policy = values[i]->sizePolicy();
    policy.setHorizontalPolicy(QSizePolicy::Ignored);
    policy.setRetainSizeWhenHidden(true);
    values[i]->setSizePolicy(policy);
    policy = label->sizePolicy();
    policy.setRetainSizeWhenHidden(true);
    label->setSizePolicy(policy);
    grid->addWidget(label, row, col);
    grid->addWidget(values[i], row, col + 1);
  }
  // Labels reserve their translated width even while unavailable. Numeric text
  // never changes the allocation of the two equally stretched value columns.
  for (int col : {0, 2}) {
    int width = 0;
    for (int row = 0; row < 5; ++row)
      width = std::max(width, labels[row + (col ? 5 : 0)]->sizeHint().width());
    for (int row = 0; row < 5; ++row)
      labels[row + (col ? 5 : 0)]->setFixedWidth(width);
  }
  grid->setColumnMinimumWidth(1, 140);
  grid->setColumnMinimumWidth(3, 140);
  grid->setColumnStretch(1, 1);
  grid->setColumnStretch(3, 1);
  l->addLayout(grid);
  statusLabel = plain(this);
  statusLabel->setObjectName("status");
  l->addWidget(statusLabel);
  pathLabel = plain(this);
  pathLabel->setObjectName("path");
  pathLabel->setLayoutDirection(Qt::LeftToRight);
  // Two lines, the item's folder and its name, each shortened to fit.
  pathLabel->setText(" \n ");
  pathLabel->setMinimumHeight(pathLabel->sizeHint().height());
  for (auto *line : {statusLabel, pathLabel}) {
    auto lines = line->sizePolicy();
    lines.setHorizontalPolicy(QSizePolicy::Ignored);
    line->setSizePolicy(lines);
  }
  l->addWidget(pathLabel);
  bar = new QProgressBar(this);
  bar->setObjectName("progress");
  bar->setTextVisible(false);
  l->addWidget(bar);
  messages = table(this, false);
  auto policy = messages->sizePolicy();
  policy.setRetainSizeWhenHidden(true);
  messages->setSizePolicy(policy);
  // As upstream's list (ProgressDialog2.cpp OnNotify, CopyToClipboard): Ctrl+C
  // or Ctrl+Insert copies the selected rows, every row when none is selected,
  // each with a line break and without its number; Ctrl+A selects all.
  auto *copy = new QAction(messages);
  copy->setObjectName("copy");
  copy->setShortcuts({QKeySequence::Copy, QKeySequence(Qt::CTRL | Qt::Key_Insert)});
  copy->setShortcutContext(Qt::WidgetShortcut);
  messages->addAction(copy);
  messages->installEventFilter(new CopyKeys(copy, messages));
  connect(copy, &QAction::triggered, this, [this] {
    std::vector<int64_t> rows;
    for (int row = 0; row < messages->rowCount(); ++row)
      if (messages->selectionModel()->isRowSelected(row, {}))
        rows.push_back(row);
    const int64_t count = int64_t(rows.size());
    int64_t read = ZPFM_OK;
    const QByteArray text = zpfSizedBytes(
        [&](char *out, int64_t capacity) {
          return zpf_progress_messages_text(state, rows.data(), count, out, capacity);
        },
        &read);
    // Text that cannot be made (out of memory) is said, not left uncopied in silence.
    if (read != ZPFM_OK) {
      zpfWarning(this, operation, zpfEngineError(read));
      return;
    }
    QApplication::clipboard()->setText(QString::fromUtf8(text));
  });
  l->addWidget(messages, 1);
  auto *buttons = new QHBoxLayout;
  buttons->setObjectName("actions");
  buttons->addStretch();
  // Their words, states and the default are the core's (refresh).
  background = new QPushButton(this);
  background->setObjectName("background");
  connect(background, &QPushButton::clicked, this, [this] {
    zpf_schedule_set(scheduling, zpf_schedule_status(scheduling) == 1 ? 1 : 0);
    refresh();
  });
  pauseButton = new QPushButton(this);
  pauseButton->setObjectName("pause");
  cancelButton = new QPushButton(this);
  cancelButton->setObjectName("cancel");
  for (auto *b : {background, pauseButton, cancelButton}) {
    b->setAutoDefault(false);
    buttons->addWidget(b);
  }
  l->addLayout(buttons);
  connect(pauseButton, &QPushButton::clicked, this, [this] {
    zpf_progress_pause(state);
    refresh();
  });
  connect(cancelButton, &QPushButton::clicked, this, &ZpfProgressDialog::reject);
  resize(570, 350);
  refresh();
  if (opened)
    opened(this);
}
std::function<void(ZpfProgressDialog *)> ZpfProgressDialog::opened;
ZpfProgressDialog::ZpfProgressDialog(int64_t operation, QWidget *parent, const char *method)
    : ZpfProgressDialog(zpfOperationTitle(operation, method), parent) {
  int64_t rows = ZPF_OPERATION_ROWS_COMPRESSION;
  zpf_operation_title_text(operation, method, &rows, nullptr, nullptr, nullptr, 0);
  if (!(rows & ZPF_OPERATION_ROWS_COMPRESSION))
    showCompressionInfo(false);
}
std::function<void(const QString &)> ZpfProgressDialog::mainTitle;
ZpfProgressDialog::~ZpfProgressDialog() {
  if (mainTitle)
    mainTitle({});
  zpf_taskbar_release(taskbar);
  ZpfDesktop::publishProgress();
  zpf_schedule_close(scheduling);
  zpf_progress_close(state);
}
void ZpfProgressEvents::take(int64_t kind, const char *path, int64_t result) {
  const auto changes = zpf_operation_event_changes(kind, result);
  if (changes <= 0)
    return;
  const QString text = QString::fromUtf8(path ? path : "");
  const QString words =
      changes & ZPF_EVENT_STATUS ? zpfCoreText(zpf_operation_event_status, kind, path, result) : QString();
  std::lock_guard<std::mutex> lock(mutex);
  if (changes & ZPF_EVENT_STATUS)
    status = words;
  if (changes & ZPF_EVENT_ITEM)
    item = text;
  if (changes & ZPF_EVENT_TITLE)
    title = text;
}
int64_t ZpfProgressEvents::observe(void *self, const ZpfArchiveProgress *snapshot) {
  auto &events = *static_cast<ZpfProgressEvents *>(self);
  std::lock_guard<std::mutex> lock(events.mutex);
  events.sizes = *snapshot;
  events.sized = true;
  return 0;
}
int ZpfProgressDialog::update(const zpf_progress_update &u, const QString &s, const QString &p) {
  int r = taken(zpf_progress_update_set(state, &u, s.toUtf8().constData(), p.toUtf8().constData()));
  refresh();
  return r;
}
int ZpfProgressDialog::taken(int r) {
  if (r == -2 && failed == ZPFM_OK)
    failed = ZPFM_ERR_NO_MEM;
  return r;
}
int ZpfProgressDialog::display(const zpf_progress_update &u) {
  QString status, item, title;
  bool sized;
  ZpfArchiveProgress sizes;
  {
    std::lock_guard<std::mutex> lock(shown.mutex);
    status = shown.status;
    item = shown.item;
    title = shown.title;
    sized = shown.sized;
    sizes = shown.sizes;
  }
  // The counters are the operation's progress; the sizes only the unpacked
  // and packed sizes (an operation's stages report them separately).
  int r = zpf_progress_update_set(state, &u, status.toUtf8().constData(), item.toUtf8().constData());
  if (!r)
    r = zpf_progress_title_name_set(state, title.toUtf8().constData());
  if (!r && sized)
    r = zpf_progress_compression_set(state, sizes.input, sizes.output);
  taken(r);
  refresh();
  return r;
}
void ZpfProgressDialog::showCompressionInfo(bool on) {
  zpf_progress_compression_info_set(state, on ? 1 : 0);
  refresh();
}
int ZpfProgressDialog::addMessage(const QString &text) {
  int r = taken(zpf_progress_message_add(state, text.toUtf8().constData()));
  if (r == -2)
    outOfMemory();
  refresh();
  return r;
}
void ZpfProgressDialog::outOfMemory() {
  taken(-2);
  // A row lost is said in a box, once, and the window then stays open rather
  // than close as though nothing were listed. While the window shows, the
  // box comes from its loop, not inside the caller: a worker's 20 ms timer
  // would run again in the box's own loop.
  if (rowLost)
    return;
  rowLost = true;
  const auto say = [this] {
    zpfWarning(this, operation, zpfEngineError(ZPFM_ERR_NO_MEM));
  };
  if (isVisible())
    QMetaObject::invokeMethod(this, say, Qt::QueuedConnection);
  else
    say();
}
void ZpfProgressDialog::finish() {
  zpf_progress_finish(state);
  refresh();
}
void ZpfProgressDialog::cancelNow() {
  if (!zpf_progress_cancel_begin(state))
    zpf_progress_cancel_resolve(state, 1);
}
void ZpfProgressDialog::refresh() {
  zpf_progress_info i{};
  zpf_progress_get(state, &i);
  zpf_schedule_info scheduleInfo{};
  zpf_schedule_get(scheduling, &scheduleInfo);
  const int schedulingState = int(scheduleInfo.state);
  // The buttons as upstream's window shows them (zpf_progress_buttons):
  // Background is the default while the operation runs, Close at the end.
  zpf_progress_button shown[ZPF_P_BUTTON_COUNT];
  if (!zpf_progress_buttons(state, &scheduleInfo, shown)) {
    QPushButton *const buttons[] = {background, pauseButton, cancelButton};
    for (int b = 0; b < ZPF_P_BUTTON_COUNT; ++b) {
      buttons[b]->setText(zpfTr(shown[b].text));
      buttons[b]->setEnabled(shown[b].enabled);
      buttons[b]->setDefault(shown[b].preferred);
      buttons[b]->setVisible(shown[b].shown);
    }
  }
  background->setToolTip(
      schedulingState < 0 ? zpfCoreText(zpf_schedule_failure_text)
      : schedulingState == 0
          ? zpfTr("Background scheduling unavailable: no registered normal-policy worker.")
          : zpfTr(
                "Linux CPU scheduling: Background uses batch policy for this operation and its codec workers; Foreground restores normal policy. I/O priority is unchanged."));
  // Upstream's taskbar state: the bar, paused, or after errors were shown.
  // A finished or cancelled operation lets the one before show again, while
  // its window stays open with its messages (as Swift's Dock).
  if (taskbar && (i.finished || i.cancelled)) {
    zpf_taskbar_release(taskbar);
    taskbar = 0;
  } else if (taskbar &&
             zpf_taskbar_set(taskbar, i.percent, i.paused, i.messages > 0 ? 1 : 0) == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  const bool sent = ZpfDesktop::publishProgress();
  bar->setToolTip(
      sent ? zpfTr("Plasma taskbar progress published (requires the registered 7zpfm launcher).")
           : zpfTr("Taskbar progress unavailable: no session bus. In-window progress remains available."));
  // Upstream's title: "Paused", the percentage, "Background", the operation.
  const QByteArray title = operation.toUtf8();
  zpfSetWindowTitle(this, zpfCoreText(zpf_progress_title_text, static_cast<const zpf_progress *>(state),
                                      title.constData(), int64_t(schedulingState == 2)));
  if (mainTitle)
    mainTitle(zpfCoreText(zpf_progress_main_title_text, static_cast<const zpf_progress *>(state),
                          title.constData(), int64_t(schedulingState == 2)));
  for (int n = 0; n < ZPF_P_FIELD_COUNT; ++n)
    values[n]->setText(QString::fromUtf8(zpf_progress_value(state, n)));
  values[ZPF_P_FILES]->setText(values[ZPF_P_FILES]->text() + values[ZPF_P_FILES_TOTAL]->text());
  // Which rows show, as upstream's window shows them: labels with blank
  // values while unknown (zpf_progress_field_shown).
  for (int n = 0; n < ZPF_P_FIELD_COUNT; ++n) {
    const bool on = zpf_progress_field_shown(state, n) == 1;
    labels[n]->setVisible(on);
    values[n]->setVisible(on);
  }
  const QString status = QString::fromUtf8(zpf_progress_status(state)),
                path = QString::fromUtf8(zpf_progress_path(state));
  if (status != statusText || path != pathText) {
    statusText = status;
    pathText = path;
    fitLines();
  }
  bar->setRange(0, i.percent < 0 ? 0 : 100);
  if (i.percent >= 0)
    bar->setValue(int(i.percent));
  populate(messages, state, false);
  messages->setVisible(i.messages > 0);
  // Closes with nothing listed, or after a confirmed cancel (core rule);
  // not when a row was lost (addMessage).
  if (zpf_progress_closes(state) && (!rowLost || i.cancelled))
    done(i.cancelled ? QDialog::Rejected : QDialog::Accepted);
}
void ZpfProgressDialog::fitLines() {
  const QFontMetrics metrics(pathLabel->font());
  statusLabel->setText(fitted(statusText, QFontMetrics(statusLabel->font()), statusLabel->width()));
  pathLabel->setText(fitted(pathText, metrics, pathLabel->width()));
  // The item's whole path, plain text however it reads (it comes from the archive).
  pathLabel->setToolTip(Qt::convertFromPlainText(pathText, Qt::WhiteSpacePre));
}
void ZpfProgressDialog::resizeEvent(QResizeEvent *event) {
  QDialog::resizeEvent(event);
  fitLines();
}
// Cancel, Escape and the close button: the core's question while the
// operation runs, held while it asks; Close at the end (zpf_progress_buttons).
void ZpfProgressDialog::reject() {
  zpf_progress_button shown[ZPF_P_BUTTON_COUNT];
  if (zpf_progress_buttons(state, nullptr, shown) || !shown[ZPF_P_BUTTON_CANCEL].enabled)
    return;
  const char *question = shown[ZPF_P_BUTTON_CANCEL].question;
  if (!question) {
    QDialog::reject();
    return;
  }
  if (zpf_progress_cancel_begin(state))
    return;
  refresh();
  auto answer = zpfQuestion(this, operation, zpfTr(question),
                            QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes);
  zpf_progress_cancel_resolve(state, answer == QMessageBox::Yes);
  refresh();
}

void zpfShowResults(QWidget *parent, bool hash, const QString &title, const QStringList &reports) {
  if (reports.isEmpty())
    return;
  if (!hash) {
    QMessageBox box(QMessageBox::Information, zpfWindowTitle(title), reports.join('\n'), QMessageBox::Ok,
                    parent);
    box.setObjectName("ZpfTestResults");
    box.setTextFormat(Qt::PlainText);
    zpfBoxText(box);
    box.exec();
    return;
  }
  QDialog d(parent);
  d.setObjectName("ZpfChecksumInformation");
  zpfSetWindowTitle(&d, zpfTr("Checksum information"));
  auto *layout = new QVBoxLayout(&d);
  auto *list = new ZpfWholeRows(int(reports.size()), 2, &d);
  list->setObjectName("results");
  list->horizontalHeader()->hide();
  list->verticalHeader()->hide();
  list->setEditTriggers(QAbstractItemView::NoEditTriggers);
  list->setSelectionBehavior(QAbstractItemView::SelectRows);
  list->setWordWrap(false);
  // Each report's name and value, as the core splits it.
  for (int row = 0; row < reports.size(); ++row) {
    list->setItem(row, 0, new QTableWidgetItem(zpfRowsText(ZPF_ROWS_NAME, {reports[row]})));
    list->setItem(row, 1, new QTableWidgetItem(zpfRowsText(ZPF_ROWS_VALUE, {reports[row]})));
  }
  list->resizeColumnToContents(0);
  list->fit(0);
  // As upstream's list (ListViewDialog.cpp): Ctrl+C or Ctrl+Insert copies the
  // selected rows, each "name: value" and a line break; Ctrl+A selects every
  // row; Delete removes the selected rows.
  auto *copy = new QAction(list);
  copy->setObjectName("copy");
  copy->setShortcuts({QKeySequence::Copy, QKeySequence(Qt::CTRL | Qt::Key_Insert)});
  list->addAction(copy);
  QObject::connect(copy, &QAction::triggered, list, [list] {
    QStringList rows;
    for (int row = 0; row < list->rowCount(); ++row)
      if (list->selectionModel()->isRowSelected(row, {}))
        for (int column : {0, 1})
          rows << list->item(row, column)->text();
    // Text that cannot be made (out of memory) is said, not left uncopied in silence.
    int64_t result = ZPFM_OK;
    const QString text = zpfRowsText(ZPF_ROWS_COPY, rows, &result);
    if (result != ZPFM_OK)
      zpfWarning(list, zpfTr("Checksum information"), zpfEngineError(result));
    else
      QApplication::clipboard()->setText(text);
  });
  auto *remove = new QAction(list);
  remove->setObjectName("remove");
  remove->setShortcut(QKeySequence::Delete);
  list->addAction(remove);
  QObject::connect(remove, &QAction::triggered, list, [list] {
    for (int row = list->rowCount() - 1; row >= 0; --row)
      if (list->selectionModel()->isRowSelected(row, {}))
        list->removeRow(row);
  });
  layout->addWidget(list);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
  layout->addWidget(buttons);
  d.resize(680, 420);
  d.exec();
}

bool zpfAskMemory(QWidget *parent, const ZpfMemoryRequest &request, const ZpfMemoryDialog &shape,
                  ZpfMemoryAnswer &answer, ZpfMemoryAnswer &kept) {
  QDialog d(parent);
  d.setObjectName("ZpfMemoryRequest");
  zpfSetWindowTitle(&d, zpfTr("Memory usage request"));
  // The core words the request and gives its controls (zpf_memory_request_answer).
  auto *layout = new QVBoxLayout(&d);
  auto *message = new QLabel(zpfCoreText(zpf_memory_request_text, &request), &d);
  message->setObjectName("message");
  message->setTextFormat(Qt::PlainText);
  layout->addWidget(message);
  auto *save = new QCheckBox(zpfTr("Change allowed limit for next operations"), &d);
  layout->addWidget(save);
  auto *row = new QHBoxLayout;
  auto *limit = new ZpfLimitSpin(&d);
  limit->empty = true;
  limit->setRange(-1, int(shape.typed));
  limit->arrowsLeast = int(shape.least);
  limit->arrowsMost = int(shape.most);
  limit->setValue(int(std::min(shape.initial, shape.typed)));
  limit->setEnabled(false);
  row->addWidget(limit);
  auto *unit = new QLabel(zpfCoreText(zpf_memory_request_unit_text, &request), &d);
  unit->setObjectName("unit");
  row->addWidget(unit);
  row->addStretch();
  layout->addLayout(row);
  QObject::connect(save, &QCheckBox::toggled, limit, &QSpinBox::setEnabled);
  auto *group = new QGroupBox(zpfTr("Action"), &d);
  auto *actions = new QVBoxLayout(group);
  auto *allow = new QRadioButton(zpfTr("&Allow archive unpacking"), group);
  auto *skip = new QRadioButton(zpfTr("&Skip archive unpacking"), group);
  auto *again = new QCheckBox(zpfTr("&Repeat selected action for current operation"), group);
  allow->setObjectName("allow");
  skip->setObjectName("skip");
  save->setObjectName("save");
  limit->setObjectName("limit");
  again->setObjectName("remember");
  (shape.fits ? allow : skip)->setChecked(true);
  actions->addWidget(allow);
  actions->addWidget(skip);
  actions->addWidget(again);
  again->setVisible(shape.remember);
  layout->addWidget(group);
  auto *buttons = new QDialogButtonBox(&d);
  buttons->addButton(zpfTr("&Continue"), QDialogButtonBox::AcceptRole)->setObjectName("continue");
  buttons->addButton(QDialogButtonBox::Cancel);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
  layout->addWidget(buttons);
  // As upstream's Continue: a limit the core refuses is said and the
  // question stays (the field holds whole numbers in its range, or nothing).
  while (d.exec() == QDialog::Accepted) {
    const QByteArray typed = limit->value() < 0 ? QByteArray() : QByteArray::number(limit->value());
    const ZpfMemoryChoice choice{sizeof choice, skip->isChecked(), save->isChecked(), again->isChecked(),
                                 typed.constData()};
    const int64_t r = zpf_memory_request_answer(&request, &choice, nullptr, &kept, &answer);
    if (r == ZPFM_OK)
      return true;
    zpfWarning(&d, zpfTr("Memory usage request"), zpfEngineError(r));
  }
  return false;
}

int64_t ZpfMemoryRequestScope::ask(void *self, const ZpfMemoryRequest *request, ZpfMemoryAnswer *answer) {
  auto &scope = *static_cast<ZpfMemoryRequestScope *>(self);
  // An answer the operation repeats is given without asking.
  ZpfMemoryDialog shape{sizeof shape, 0, 0, 0, 0, 0, 0};
  const int64_t asked = zpf_memory_request_answer(request, nullptr, &shape, &scope.kept, answer);
  if (asked != ZPF_MEMORY_ASK)
    return asked == ZPFM_OK ? 0 : 1;
  // The question's text holds the operation's archive and item names: out of
  // memory asking it, or posting it, refuses, and ends the operation as out
  // of memory, not 7zpfm (the worker's callbacks then answer stop).
  bool accepted = false, failed = false;
  try {
    QMetaObject::invokeMethod(
        scope.dialog,
        [&] {
          try {
            accepted = zpfAskMemory(scope.dialog, *request, shape, *answer, scope.kept);
          } catch (const std::bad_alloc &) {
            failed = true;
          }
        },
        Qt::BlockingQueuedConnection);
  } catch (const std::bad_alloc &) {
    failed = true;
  }
  if (failed) {
    int64_t none = ZPFM_OK;
    scope.workerFlags.failure.compare_exchange_strong(none, ZPFM_ERR_NO_MEM);
  }
  return accepted ? 0 : 1;
}
