/*
 * An operation's worker thread, for every Linux frontend: the flags its
 * engine callbacks answer with (ZpfWorkerFlags), the result an exception
 * stands for, the thread's start and its scope in the operation's schedule.
 * Each frontend runs the worker under its own window and loop (Qt's
 * operation_worker.h, GTK's progress_window.h).
 */
#ifndef ZPF_LINUX_WORKER_THREAD_H
#define ZPF_LINUX_WORKER_THREAD_H

#include "../../abi/zpfm.h"
#include "../../abi/progress/zpfm_progress.h"
#include "../../abi/schedule/zpfm_schedule.h"
#include <atomic>
#include <cstdint>
#include <new>
#include <system_error>
#include <thread>
#include <utility>

struct ZpfWorkerFlags {
  std::atomic<bool> cancelled{false}, done{false};
  // The operation's clock (zpfRunWorker): its callbacks wait on it while the
  // operation is paused, and it counts the operation's time.
  zpf_progress_clock *clock = nullptr;
  // For a progress callback: waits while paused, as upstream's CheckStop;
  // nonzero to stop.
  int64_t check() const {
    if (clock && zpf_progress_clock_wait(clock) != ZPFM_OK)
      return 1;
    return stopping() ? 1 : 0;
  }
  int64_t result = ZPFM_ERR_INTERNAL;
  // Why a callback stopped the operation (zpfCallbackFailed), else ZPFM_OK.
  std::atomic<int64_t> failure{ZPFM_OK};
  // zpfRunWorker has shown why nothing ran (a worker that could not start):
  // the caller does not say it again.
  bool told = false;
  // The answer for the engine's callbacks: stop after a cancel, or once a
  // callback has failed (memory that has run out ends the operation).
  bool stopping() const { return cancelled || failure != ZPFM_OK; }
};

// The result an exception stands for, called from a catch handler: out of
// memory, or an internal error.
inline int64_t zpfExceptionResult() noexcept {
  try {
    throw;
  } catch (const std::bad_alloc &) {
    return ZPFM_ERR_NO_MEM;
  } catch (...) {
    return ZPFM_ERR_INTERNAL;
  }
}

// For an engine callback's catch handler: no exception may go back into the
// engine. Returns the callback's stop answer; the operation then reports what
// the exception stands for, not the cancel the engine returns.
inline int64_t zpfCallbackFailed(ZpfWorkerFlags &flags) noexcept {
  int64_t none = ZPFM_OK;
  flags.failure.compare_exchange_strong(none, zpfExceptionResult());
  return 1;
}

// Starts a worker thread: ZPFM_OK, or THREAD when the system will not create
// one (a process or thread limit), NO_MEM when memory has run out.
template <class Body> int64_t zpfStartThread(std::thread &thread, Body &&body) noexcept {
  try {
    thread = std::thread(std::forward<Body>(body));
    return ZPFM_OK;
  } catch (const std::system_error &e) {
    return e.code() == std::errc::not_enough_memory ? ZPFM_ERR_NO_MEM : ZPFM_ERR_THREAD;
  } catch (...) {
    return zpfExceptionResult();
  }
}

// Dedicated worker scope; descendants created by the engine inherit this job.
class ZpfOperationScheduleScope {
  bool entered;

public:
  explicit ZpfOperationScheduleScope(zpf_schedule *job) : entered(zpf_schedule_enter(job) == 0) {}
  ~ZpfOperationScheduleScope() {
    if (entered)
      zpf_schedule_leave();
  }
  ZpfOperationScheduleScope(const ZpfOperationScheduleScope &) = delete;
};

#endif
