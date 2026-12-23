#ifndef ZPF_QT_PROGRESS_DIALOG_H
#define ZPF_QT_PROGRESS_DIALOG_H
#include <QDialog>
#include <QStringList>
#include <functional>
#include <mutex>
#include "../../abi/progress/zpfm_progress.h"
#include "../../abi/archive/zpfm_compression_progress.h"
#include "../../abi/archive/zpfm_memory.h"
#include "../../abi/schedule/zpfm_schedule.h"
class QLabel;
class QPushButton;
class QProgressBar;
class QTableWidget;
class ZpfMessagesDialog : public QDialog {
public:
  explicit ZpfMessagesDialog(const zpf_progress *model, QWidget *parent = nullptr);
};
// Upstream's "7-Zip: Diagnostic messages" after a drag out of a panel whose
// copy listed messages (PanelDrag.cpp): rows, one per line, as its progress
// window listed them. Nothing for none.
void zpfShowDragMessages(QWidget *parent, const QStringList &rows);
// What an operation's events and sizes put in its progress window, kept from
// any thread (the worker's callbacks) until the window shows them
// (ZpfProgressDialog::display): the status, the item and the title's file name as
// the core says each event changes them (zpf_operation_event_changes), and
// the latest sizes (zpf_archive_progress_install).
class ZpfProgressEvents {
public:
  // An engine event (ZpfmUpdateCallbacks.event's kind, path and result).
  void take(int64_t kind, const char *path, int64_t result);
  // A size observer (ZpfArchiveProgressFn) for this; never cancels.
  static int64_t observe(void *self, const ZpfArchiveProgress *snapshot);

private:
  friend class ZpfProgressDialog;
  std::mutex mutex;
  QString status, item, title;
  bool sized = false;
  ZpfArchiveProgress sizes{-1, -1, -1, -1, -1, -1};
};
class ZpfProgressDialog : public QDialog {
public:
  explicit ZpfProgressDialog(const QString &title, QWidget *parent = nullptr);
  // An operation's window (ZPF_OPERATION_*): its title and the rows it shows,
  // as the core gives them (zpf_operation_title_text); method names a hash
  // inside an archive.
  explicit ZpfProgressDialog(int64_t operation, QWidget *parent = nullptr, const char *method = nullptr);
  ~ZpfProgressDialog() override;
  // GUI-thread only. The coordinator observes model() for pause/abort and calls
  // finish() after its worker exits. Closing never kills a thread or fakes success.
  // Null when the model could not be made (out of memory): zpfRunWorker
  // then runs nothing and says so.
  zpf_progress *model() const { return state; }
  const QString &title() const { return operation; }
  zpf_schedule *schedule() const { return scheduling; }
  // update, display and addMessage give the model's result; its out of
  // memory (-2: a row or an update holds an archive item's path) is latched
  // as the window's failure.
  int update(const zpf_progress_update &u, const QString &status, const QString &path);
  // What events() holds, with u's counters and elapsed time.
  int display(const zpf_progress_update &u);
  ZpfProgressEvents &events() { return shown; }
  // Upstream's ShowCompressionInfo (zpf_progress_compression_info_set).
  void showCompressionInfo(bool on);
  // A row the model cannot take is said in a box, once, and the window then
  // does not close by itself, unless cancelled.
  int addMessage(const QString &text);
  // Out of memory in the window's work for its operation, latched: ZPFM_OK
  // while none. Its worker's driver (zpfRunWorker, Copy's own) stops the
  // worker with it and gives it as the operation's result
  // (zpfTakeWindowFailure).
  int64_t failure() const { return failed; }
  // Out of memory in the poll's work for its operation outside the model
  // (a std::bad_alloc making its rows and updates: zpfForOperation), as a
  // row lost: latched as the failure, said in a box once, the window kept
  // open.
  void outOfMemory();
  void finish();
  // Cancels the operation without asking, when its window goes before it
  // finished: its worker stops at its next check, also when it waits.
  void cancelNow();
  void refresh();
  void reject() override;
  // Told of each window as it is made, before its operation starts. Tests
  // act on it themselves; nothing in the application.
  static std::function<void(ZpfProgressDialog *)> opened;
  // Shows the operation's title on the main window (zpf_progress_main_title_text),
  // empty once its window closes. None in a desktop action's window.
  static std::function<void(const QString &)> mainTitle;

protected:
  void resizeEvent(QResizeEvent *event) override;

private:
  void fitLines();
  // r, a model write's result, its -2 latched as out of memory.
  int taken(int r);
  ZpfProgressEvents shown;
  int64_t failed = ZPFM_OK;
  bool rowLost = false;
  zpf_progress *state = nullptr;
  zpf_schedule *scheduling = nullptr;
  int64_t taskbar = 0; // this operation's taskbar lease
  QString operation;
  // The status and item lines whole; their labels show each shortened in its
  // middle to the window's width, as upstream's ReduceString.
  QString statusText, pathText;
  QLabel *values[ZPF_P_FIELD_COUNT], *labels[ZPF_P_FIELD_COUNT], *statusLabel, *pathLabel;
  QPushButton *pauseButton, *cancelButton, *background;
  QProgressBar *bar;
  QTableWidget *messages;
};
// What a Test or hash shows once its window is done, as upstream shows it
// (zpf_progress_results_shown): a Test's summary in a message box titled
// title, a hash's "Checksum information" list, each report a name, a tab and
// its value. Nothing for no reports.
void zpfShowResults(QWidget *parent, bool hash, const QString &title, const QStringList &reports);
// Upstream's "Memory usage request" (MemDialog.rc): a decoder needs more memory
// than the limit. The dialog shows shape's controls; fills answer, and kept
// when the answer is to be repeated (zpf_memory_request_answer); false is
// Cancel.
bool zpfAskMemory(QWidget *parent, const ZpfMemoryRequest &request, const ZpfMemoryDialog &shape,
                  ZpfMemoryAnswer &answer, ZpfMemoryAnswer &kept);
// Installs the worker thread's memory request function for one operation,
// asking over its progress dialog; an answer kept repeats without asking.
// Out of memory asking it refuses, and is the operation's failure in flags.
struct ZpfWorkerFlags;
class ZpfMemoryRequestScope {
  ZpfProgressDialog *dialog;
  ZpfWorkerFlags &workerFlags;
  ZpfMemoryAnswer kept{};
  static int64_t ask(void *self, const ZpfMemoryRequest *request, ZpfMemoryAnswer *answer);

public:
  ZpfMemoryRequestScope(ZpfProgressDialog *progress, ZpfWorkerFlags &worker)
      : dialog(progress), workerFlags(worker) {
    zpf_memory_request_install(ask, this);
  }
  ~ZpfMemoryRequestScope() { zpf_memory_request_install(nullptr, nullptr); }
  ZpfMemoryRequestScope(const ZpfMemoryRequestScope &) = delete;
};
#endif
