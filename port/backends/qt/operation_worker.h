// One worker and progress sequence for Qt operations. The operation runs on a
// worker thread under the dialog's schedule while the dialog's event loop
// runs. The operation's callbacks wait while it is paused through the core's
// clock (zpf_progress_clock_wait), which also counts its time. Every 20 ms the
// dialog's Cancel is copied into the flags, and update() refreshes the dialog
// with that time. When the operation returns, the worker is joined, done()
// runs with the same time and the dialog finishes. Closing the dialog early
// cancels the worker and joins it. A password is asked by zpfAskPassword;
// the core reports one that fails (zpfm_password_retry.h).
//
// An operation that cannot start, or that runs out of memory on its worker
// or in its window's work for it (its rows and updates, the poll's copies,
// the memory question: zpfTakeWindowFailure, zpfForOperation), ends with its
// reason; the application goes on. Upstream's progress threads return the
// error of a thread they cannot create.
#ifndef ZPF_OPERATION_WORKER_H
#define ZPF_OPERATION_WORKER_H

#include "../../abi/archive/zpfm_archive.h"
#include "../../abi/archive/zpfm_password_retry.h"
#include "../../abi/zpfm.h"
#include "../../core/os/fatal_exit.hpp"
#include "engine_error.h"
#include "plain_message.h"
#include "progress_dialog.h"
#include "worker_thread.h"
#include <QBoxLayout>
#include <QByteArray>
#include <QCheckBox>
#include <QInputDialog>
#include <QMetaObject>
#include <QStringList>
#include <QThread>
#include <QTimer>
#include <functional>
#include <mutex>
#include <thread>

// The store the password question reads and keeps its Show password in, and
// the replace question reads View > Time > UTC from (replace_dialog.cpp): the
// application's engine link's settings, which zpfConnectPanels gives it.
// Without one the question starts with the box unchecked and keeps nothing,
// and the replace question shows local time.
struct ZpfPasswordStore {
  int64_t (*get)(const char *key, int64_t type, ZpfmSetting *out, char *text, int64_t capacity) = nullptr;
  int64_t (*set)(const char *key, int64_t type, const ZpfmSetting *value) = nullptr;
};
inline ZpfPasswordStore &zpfPasswordSettings() {
  static ZpfPasswordStore store;
  return store;
}

// Upstream's password question (PasswordDialog.rc: "Enter password",
// "Enter password:", "&Show password"), for the engine's password callback,
// asked on owner's thread from a worker or from that thread itself. With the
// operation's clock it waits while the cancel question is open and is not
// asked once the operation is cancelled (ZPFM_ERR_ABORTED); otherwise it is
// asked at once, paused or not, as upstream asks it. Show password starts and
// is kept as the core says for the kind of question the engine asks
// (zpf_password_show_load and _save). A NUL is refused and the question shown
// again. ZPFM_OK with *answer, ZPF_PASSWORD_DECLINED for its Cancel,
// ZPFM_ERR_NO_MEM when memory has run out; out of memory saving a changed
// Show password ends 7zpfm at the fatal exit, with no answer given. A clock
// is given only from a worker: on owner's thread its wait would hold the
// window.
inline int64_t zpfAskPassword(QWidget *owner, zpf_progress_clock *clock, QByteArray &answer) noexcept {
  // Read on the thread the engine asks on.
  const int64_t kind = zpf_password_question_kind();
  // The cancel question can open between the wait and the question's turn on
  // owner's thread: the question then waits again.
  constexpr int64_t again = 2;
  int64_t result = again;
  while (result == again) {
    if (clock && zpf_progress_clock_ask(clock) != ZPFM_OK)
      return ZPFM_ERR_ABORTED;
    result = ZPF_PASSWORD_DECLINED;
    auto ask = [&] {
      if (clock) {
        const auto ready = zpf_progress_clock_may_ask(clock);
        if (ready != ZPFM_OK) {
          result = ready == 1 ? again : ZPFM_ERR_ABORTED;
          return;
        }
      }
      try {
        const ZpfPasswordStore settings = zpfPasswordSettings();
        const bool store = settings.get && settings.set;
        const int64_t loaded = store ? zpf_password_show_load(kind, settings.get) : 0;
        if (loaded == ZPFM_ERR_NO_MEM) {
          result = loaded;
          return;
        }
        bool shown = loaded == 1;
        for (;;) {
          QInputDialog input(owner);
          input.setObjectName("ZpfPasswordQuestion");
          zpfSetWindowTitle(&input, zpfTr("Enter password"));
          input.setLabelText(zpfTr("Enter password:"));
          input.setTextEchoMode(shown ? QLineEdit::Normal : QLineEdit::Password);
          auto *show = new QCheckBox(zpfTr("&Show password"), &input);
          show->setObjectName("show_password");
          show->setChecked(shown);
          QObject::connect(show, &QCheckBox::toggled, &input, [&input](bool on) {
            input.setTextEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
          });
          // Below the field, above OK and Cancel, as upstream's dialog has it
          // (sizeHint makes the dialog's layout).
          input.sizeHint();
          if (auto *rows = qobject_cast<QBoxLayout *>(input.layout()))
            rows->insertWidget(rows->count() - 1, show);
          else if (input.layout())
            input.layout()->addWidget(show);
          const bool ok = input.exec() == QDialog::Accepted;
          shown = show->isChecked();
          if (!ok)
            return;
          const QByteArray bytes = input.textValue().toUtf8();
          if (zpf_archive_password_check_text(nullptr, nullptr, bytes.constData(), bytes.size()) ==
              ZPF_ARCHIVE_PASSWORD_NUL) {
            zpfWarning(owner, zpfTr("Enter password"), zpfFrontendText(ZPF_FRONTEND_TEXT_PASSWORD_NUL));
            continue;
          }
          // As upstream, OK keeps a change of a reading question's box; a
          // failed save is ignored, as upstream ignores Save_ShowPassword's,
          // but out of memory there, a settings save, ends 7zpfm at the
          // fatal exit (fatal_exit.hpp) before any answer is given.
          if (store && zpf_password_show_save(kind, loaded, shown ? 1 : 0, settings.set) == ZPFM_ERR_NO_MEM)
            zpf::out_of_memory_exit();
          answer = bytes;
          result = ZPFM_OK;
          return;
        }
      } catch (...) {
        result = ZPFM_ERR_NO_MEM;
      }
    };
    if (!owner || QThread::currentThread() == owner->thread()) {
      ask();
    } else {
      // Posting the question allocates: memory that has run out says so.
      try {
        QMetaObject::invokeMethod(owner, ask, Qt::BlockingQueuedConnection);
      } catch (...) {
        return ZPFM_ERR_NO_MEM;
      }
    }
  }
  return result;
}

// One operation's state for its worker (zpfRunWorker): what the engine's
// callbacks report, for its progress window. progress, password and
// operationEvent are those callbacks (ZpfmUpdateCallbacks), with the state as
// their user.
struct ZpfWorkerState : ZpfWorkerFlags {
  int64_t total = -1, completed = -1, files = -1, filesTotal = -1; // guarded together by mutex
  int64_t firstListed = 0;                                         // result of the first failure listed
  std::mutex mutex;
  zpf_progress_update snapshot(int64_t elapsed) {
    std::lock_guard<std::mutex> lock(mutex);
    return {total, completed, -1, files, filesTotal, elapsed};
  }
  // What the operation's events show in its window (ZpfProgressDialog::display);
  // none for an operation whose window shows no status or item.
  ZpfProgressEvents *events = nullptr;
  // What a Test or a hash reports, for its results (zpfShowResults).
  QStringList reports;
  // The window the password is asked over, and the password given.
  ZpfProgressDialog *gui = nullptr;
  QByteArray answer;
  // Inputs left out and failures with a path, for the progress window (guarded by mutex).
  QStringList diagnostics;
  void drain(ZpfProgressDialog &dialog) {
    QStringList pending;
    {
      std::lock_guard<std::mutex> lock(mutex);
      pending.swap(diagnostics);
    }
    for (const auto &message : pending)
      dialog.addMessage(message);
  }
  // What the operation named (a member that failed, a file it could not
  // write), then the result's own line when the operation stopped at it or
  // nothing listed explains it.
  void report(ZpfProgressDialog &dialog) {
    drain(dialog);
    const auto line = zpfOperationResult(firstListed, result);
    if (!line.isEmpty())
      dialog.addMessage(line);
  }
  static int64_t progress(void *p, int64_t filesTotal, int64_t total, int64_t files, int64_t completed) {
    auto &s = *static_cast<ZpfWorkerState *>(p);
    {
      std::lock_guard<std::mutex> lock(s.mutex);
      s.total = total;
      s.completed = completed;
      s.files = files;
      s.filesTotal = filesTotal;
    }
    return s.check();
  }
  static int64_t password(void *p, const char **out) {
    auto &s = *static_cast<ZpfWorkerState *>(p);
    // A callback that failed (memory) has stopped the operation: nothing is asked.
    if (s.failure != ZPFM_OK)
      return s.failure;
    const auto r = zpfAskPassword(s.gui, s.clock, s.answer);
    if (r == ZPFM_OK)
      *out = s.answer.constData();
    return r;
  }
  // Lists each input left out, and a failure that names its input, as upstream's
  // progress window does, in the core's words; paths are shown literally.
  static int64_t operationEvent(void *p, int64_t kind, const char *path, int64_t result) {
    auto &s = *static_cast<ZpfWorkerState *>(p);
    try {
      {
        std::lock_guard<std::mutex> lock(s.mutex);
        const QString message = zpfOperationEvent(&s.firstListed, kind, path, result);
        if (!message.isEmpty())
          s.diagnostics << message;
      }
      if (s.events)
        s.events->take(kind, path, result);
    } catch (...) {
      return zpfCallbackFailed(s);
    }
    return s.stopping() ? 1 : 0;
  }
};

// Out of memory in the window's work for its operation (a row or an update
// the model could not take: they hold the archive's item paths), as a
// callback's (zpfCallbackFailed): latched in the window, it stops the
// worker through flags, whose callbacks then answer stop, and once the
// worker is done it is the operation's result.
inline void zpfTakeWindowFailure(ZpfProgressDialog &dialog, ZpfWorkerFlags &flags) {
  int64_t none = ZPFM_OK;
  if (dialog.failure() != ZPFM_OK)
    flags.failure.compare_exchange_strong(none, dialog.failure());
  if (flags.done && flags.failure != ZPFM_OK)
    flags.result = flags.failure;
}

// One part of a poll's work for its operation (an update, done, the
// window's finish): its std::bad_alloc (its copies, rows and updates hold
// archive names) ends the operation, not 7zpfm, as the window's failure
// (ZpfProgressDialog::outOfMemory), handed to flags. Other exceptions go on
// to the application's barrier.
template <typename Work>
void zpfForOperation(ZpfProgressDialog &dialog, ZpfWorkerFlags &flags, const Work &work) {
  try {
    work();
  } catch (const std::bad_alloc &) {
    dialog.outOfMemory();
  }
  zpfTakeWindowFailure(dialog, flags);
}

inline int64_t zpfRunWorker(ZpfProgressDialog &dialog, ZpfWorkerFlags &flags,
                            const std::function<int64_t()> &operation,
                            const std::function<void(qint64 activeMs)> &update,
                            const std::function<void(qint64 activeMs)> &done = {}) {
  // A window whose progress model could not be made (out of memory) runs
  // nothing and says so.
  if (!dialog.model()) {
    flags.result = ZPFM_ERR_NO_MEM;
    flags.told = true;
    zpfWarning(dialog.parentWidget(), dialog.title(), zpfEngineError(flags.result));
    return flags.result;
  }
  flags.clock = zpf_progress_clock_of(dialog.model());
  std::thread worker;
  const auto started = zpfStartThread(worker, [&] {
    ZpfOperationScheduleScope scheduling(dialog.schedule());
    ZpfMemoryRequestScope memory(&dialog, flags);
    // The sizes upstream's window shows for every operation (SetRatioInfo).
    zpf_archive_progress_install(ZpfProgressEvents::observe, &dialog.events());
    try {
      flags.result = operation();
    } catch (...) {
      flags.result = zpfExceptionResult();
    }
    zpf_archive_progress_install(nullptr, nullptr);
    if (flags.failure != ZPFM_OK)
      flags.result = flags.failure;
    flags.done = true;
  });
  // Nothing ran: the window lists why, as it lists a failure.
  if (started != ZPFM_OK) {
    flags.result = started;
    flags.told = true;
    dialog.addMessage(zpfEngineError(started));
    dialog.finish();
    // A row the window could not take is the operation's out of memory.
    if (dialog.failure() != ZPFM_OK)
      flags.result = dialog.failure();
    dialog.exec();
    return flags.result;
  }
  QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, &dialog, [&] {
    zpf_progress_info info{};
    zpf_progress_get(dialog.model(), &info);
    flags.cancelled = info.cancelled != 0;
    zpfForOperation(dialog, flags, [&] { update(zpf_progress_clock_elapsed(flags.clock)); });
    if (flags.done) {
      timer.stop();
      worker.join();
      // One latched as the worker returned, before done words the result.
      zpfTakeWindowFailure(dialog, flags);
      if (done)
        zpfForOperation(dialog, flags, [&] { done(zpf_progress_clock_elapsed(flags.clock)); });
      zpfForOperation(dialog, flags, [&] { dialog.finish(); });
    }
  });
  timer.start(20);
  dialog.exec();
  if (worker.joinable()) {
    // Closed early: the operation is cancelled, which also ends a wait.
    flags.cancelled = true;
    dialog.cancelNow();
    worker.join();
    zpfTakeWindowFailure(dialog, flags);
  }
  return flags.result;
}

#endif
