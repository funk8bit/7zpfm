// Another program, started and watched by the shared Linux layer
// (port/abi/linux/zpfm_linux_process.h), its end delivered to Qt's event
// loop: the descriptor the core gives is waited on by a thread of the watch's
// own, which takes the time as the program ends and posts the end; a timer
// looks when the system gives no descriptor or no thread. The watch's parent
// is the application, never a window: closing a window never ends the
// program, and the watch goes once the program has ended and its end has
// been handled.
#pragma once
#include "../../abi/linux/zpfm_linux_process.h"
#include "../../core/os/fatal_exit.hpp"
#include "engine_error.h"
#include "worker_thread.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <cerrno>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <poll.h>
#include <thread>
#include <vector>

class ZpfProgram final : public QObject {
public:
  using Ended = std::function<void(ZpfProgram *program, int64_t status)>;
  // The status of a program whose end could not be read (the system
  // collected it: SIGCHLD ignored, which main() undoes at startup).
  static constexpr int64_t kUnknownEnd = INT64_MIN;
  // Starts program (an absolute path, also its argv[0], as QProcess passed
  // it) with arguments, in folder, given token (none when empty): under both
  // names, as GIO gives one, the program reading the one of its display. ended
  // runs with its status (zpf_process_wait, or kUnknownEnd) once it has ended.
  // nullptr, with why in error, when it could not be started.
  static ZpfProgram *start(const QString &program, const QStringList &arguments, const QString &folder,
                           bool keepOutput, const QByteArray &token, Ended ended, QString *error) {
    std::vector<QByteArray> words{program.toUtf8()};
    for (const auto &argument : arguments)
      words.push_back(argument.toUtf8());
    std::vector<const char *> argv;
    for (const auto &word : words)
      argv.push_back(word.constData());
    const QByteArray in = folder.toUtf8();
    const QByteArray wayland = "XDG_ACTIVATION_TOKEN=" + token, x11 = "DESKTOP_STARTUP_ID=" + token;
    const char *environment[] = {wayland.constData(), x11.constData(), nullptr};
    ZpfProcess *process = nullptr;
    int64_t errnum = 0;
    const auto r = zpf_process_start_with(words.front().constData(), argv.data(), int64_t(argv.size()),
                                          folder.isEmpty() ? nullptr : in.constData(),
                                          token.isEmpty() ? nullptr : environment,
                                          keepOutput ? ZPF_PROCESS_KEEP_OUTPUT : 0, &process, &errnum);
    if (r != ZPFM_OK) {
      if (error)
        *error = errnum ? zpfSystemError(int(errnum)) : zpfEngineError(r);
      return nullptr;
    }
    return watch(process, std::move(ended));
  }
  // Watches a program the core started (zpf_mail_start).
  static ZpfProgram *watch(ZpfProcess *process, Ended ended) {
    return new ZpfProgram(process, std::move(ended));
  }
  ~ZpfProgram() override {
    const std::lock_guard<std::mutex> held(seen_->lock);
    seen_->watch = nullptr;
  }
  // What it wrote to its error output (its first 4 KiB); *read gets the
  // read's result (zpf_process_output's): the length, or why it could not be
  // read, with nothing given, which a failure's text then says
  // (zpf_process_unread_text) where an empty output would be a program that
  // wrote nothing.
  QByteArray output(int64_t *read) const {
    char said[4097] = {};
    *read = zpf_process_output(seen_->process, said, sizeof said);
    return *read < 0 ? QByteArray() : QByteArray(said);
  }
  // When it ended, taken as it ended, not as the event loop came to its end:
  // a loop held meanwhile adds nothing to the time it ran (7zFM waits for its
  // program on a thread of its own). Watched by the timer, it is the last
  // time it was seen running: never later than its end.
  const QElapsedTimer &endedAt() const { return seen_->at; }
  // Ends it now (a timeout) without waiting for its end, which a program
  // asleep where no signal reaches it would hold: the watch collects it when
  // it comes, and it is handled as any other.
  void kill() { zpf_process_end(seen_->process); }
  // Its end is no longer handled (its caller goes): the watch still
  // collects it, then goes.
  void forget() { ended_ = nullptr; }

private:
  // What the watch shares with its waiting thread, which may outlive it (the
  // application ending while the program runs): the program's handle, freed
  // by the last of the two, so its descriptor stays open while it is waited
  // on.
  struct Seen {
    explicit Seen(ZpfProcess *started) : process(started) { at.start(); }
    ~Seen() { zpf_process_free(process); }
    ZpfProcess *const process;
    std::mutex lock;
    ZpfProgram *watch = nullptr; // none once the watch has gone
    QElapsedTimer at;
  };
  ZpfProgram(ZpfProcess *process, Ended ended)
      : QObject(qApp), seen_(std::make_shared<Seen>(process)), ended_(std::move(ended)) {
    seen_->watch = this;
    const auto fd = zpf_process_fd(process);
    std::thread waiter;
    const int64_t waiting = fd >= 0 ? zpfStartThread(waiter, [seen = seen_, fd] { wait(*seen, int(fd)); })
                                    : int64_t(ZPFM_ERR_THREAD);
    if (waiting == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
    if (waiting == ZPFM_OK)
      waiter.detach();
    else
      lookOn();
  }
  // The waiting thread: the descriptor readable is the program ended.
  // Nothing of the handle is used here.
  static void wait(Seen &seen, int fd) noexcept {
    struct pollfd watched{fd, POLLIN, 0};
    while (::poll(&watched, 1, -1) < 0 && errno == EINTR) {
    }
    try {
      const std::lock_guard<std::mutex> held(seen.lock);
      seen.at.start();
      if (ZpfProgram *watch = seen.watch)
        QMetaObject::invokeMethod(watch, [watch] { watch->arrived(); }, Qt::QueuedConnection);
    } catch (const std::bad_alloc &) {
      zpf::out_of_memory_exit();
    } catch (...) {
    }
  }
  // The timer looks every 100 ms from here on.
  void lookOn() {
    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, [this] { look(); });
    timer_->start(100);
  }
  // The thread's post: an end not yet there to collect (a wait that failed)
  // is looked for by the timer.
  void arrived() {
    if (!look())
      lookOn();
  }
  // False while it runs.
  bool look() {
    int64_t status = 0;
    const auto r = zpf_process_wait(seen_->process, 0, &status);
    if (r == 0) {
      if (timer_)
        seen_->at.start();
      return false;
    }
    // Nothing looks again once its end is handled, which can show windows.
    if (timer_)
      timer_->stop();
    if (r < 0)
      status = kUnknownEnd;
    if (const auto handled = std::move(ended_)) {
      ended_ = nullptr;
      handled(this, status);
    }
    deleteLater();
    return true;
  }
  std::shared_ptr<Seen> seen_;
  Ended ended_;
  QTimer *timer_ = nullptr;
};
