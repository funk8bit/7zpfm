#include "../../abi/schedule/zpfm_schedule.h"
#include "exception_barrier.hpp"
#include "../os/fatal_exit.hpp"
#include <pthread.h>
#include <sched.h>
#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/thread_policy.h>
#endif
#include <errno.h>
#include <memory>
#include <mutex>
#include <vector>
#include <algorithm>

namespace {
struct Job {
  std::mutex mutex;
  std::vector<pthread_t> threads;
  bool background = false, error = false, supported = true;
};
thread_local std::shared_ptr<Job> current;
#ifdef __APPLE__
// Darwin precedence changes relative CPU importance for this thread only.
// It does not alter task-wide nice, I/O priority, QoS or realtime class.
constexpr int foreground_policy = 0, background_policy = -10;
int observed(pthread_t thread, int &value) {
  const auto port = pthread_mach_thread_np(thread);
  thread_extended_policy_data_t extended{};
  mach_msg_type_number_t count = THREAD_EXTENDED_POLICY_COUNT;
  boolean_t defaults = FALSE;
  int r = thread_policy_get(port, THREAD_EXTENDED_POLICY, reinterpret_cast<thread_policy_t>(&extended),
                            &count, &defaults);
  if (r || !extended.timeshare)
    return r ? r : KERN_NOT_SUPPORTED;
  thread_precedence_policy_data_t p{};
  count = THREAD_PRECEDENCE_POLICY_COUNT;
  defaults = FALSE;
  r = thread_policy_get(port, THREAD_PRECEDENCE_POLICY, reinterpret_cast<thread_policy_t>(&p), &count,
                        &defaults);
  value = p.importance;
  return r;
}
int policy(pthread_t thread, int value) {
  thread_precedence_policy_data_t p{value};
  return thread_policy_set(pthread_mach_thread_np(thread), THREAD_PRECEDENCE_POLICY,
                           reinterpret_cast<thread_policy_t>(&p), THREAD_PRECEDENCE_POLICY_COUNT);
}
#else
constexpr int foreground_policy = SCHED_OTHER, background_policy = SCHED_BATCH;
int observed(pthread_t thread, int &value) {
  sched_param p{};
  return pthread_getschedparam(thread, &value, &p);
}
int policy(pthread_t thread, int value) {
  sched_param p{};
  return pthread_setschedparam(thread, value, &p);
}
#endif
bool attach(const std::shared_ptr<Job> &job, bool child) {
  if (current)
    return false;
  std::lock_guard<std::mutex> lock(job->mutex);
  int old = 0;
  if (observed(pthread_self(), old) || (!child && old != foreground_policy) ||
      (child && old != foreground_policy && old != background_policy)) {
    job->supported = false;
    return false;
  }
  // Fixed-size bookkeeping that has to work: a thread the job cannot list for
  // want of memory ends the process (zpfm_schedule.h), before its work runs
  // unlisted.
  try {
    job->threads.push_back(pthread_self());
  } catch (const std::bad_alloc &) {
    zpf::out_of_memory_exit();
  }
  current = job;
  if (policy(pthread_self(), job->background ? background_policy : foreground_policy))
    job->error = true;
  return true;
}
void detach(void *) {
  auto job = current;
  if (!job)
    return;
  std::lock_guard<std::mutex> lock(job->mutex);
  if (policy(pthread_self(), foreground_policy))
    job->error = true;
  auto &v = job->threads;
  v.erase(std::remove_if(v.begin(), v.end(), [](pthread_t t) { return pthread_equal(t, pthread_self()); }),
          v.end());
  current.reset();
}
struct Start {
  std::shared_ptr<Job> job;
  void *(*fn)(void *);
  void *arg;
};
void *start(void *ptr) {
  std::unique_ptr<Start> data(static_cast<Start *>(ptr));
  auto fn = data->fn;
  auto arg = data->arg;
  attach(data->job, true);
  data.reset();
  void *result;
  pthread_cleanup_push(detach, nullptr);
  result = fn(arg);
  pthread_cleanup_pop(1);
  return result;
}
} // namespace
struct zpf_schedule {
  std::shared_ptr<Job> job;
};
extern "C" {
int zpf_schedule_open(int64_t version, zpf_schedule **out) {
  if (version != 1 || !out)
    return -1;
  *out = nullptr;
  return zpf::entry_or(-1, [&]() -> int {
    // As a thread's listing (attach): no memory for the job ends the process.
    try {
      *out = new zpf_schedule{std::make_shared<Job>()};
    } catch (const std::bad_alloc &) {
      zpf::out_of_memory_exit();
    }
    return 0;
  });
}
void zpf_schedule_close(zpf_schedule *s) {
  delete s;
}
int zpf_schedule_enter(zpf_schedule *s) {
  return zpf::entry_or(-1, [&]() -> int { return s && attach(s->job, false) ? 0 : -1; });
}
void zpf_schedule_leave(void) {
  zpf::entry_void("zpf_schedule_leave", [] { detach(nullptr); });
}
int zpf_schedule_get(zpf_schedule *s, zpf_schedule_info *out) {
  return zpf::entry_or(-1, [&]() -> int {
    if (!s || !out)
      return -1;
    std::lock_guard<std::mutex> lock(s->job->mutex);
    auto &j = *s->job;
    *out = {ZPF_SCHEDULE_ABI_VERSION, 0, 0};
    if (j.threads.empty())
      return 0;
    if (j.error || (!j.supported && j.background)) {
      out->state = -1;
      out->caps = ZPF_S_CAP_FOREGROUND;
    } else if (j.supported) {
      out->state = j.background ? 2 : 1;
      out->caps = ZPF_S_CAP_BACKGROUND | ZPF_S_CAP_FOREGROUND;
    }
    return 0;
  });
}
int zpf_schedule_status(zpf_schedule *s) {
  return zpf::entry_or(-1, [&]() -> int {
    zpf_schedule_info i{};
    zpf_schedule_get(s, &i);
    return int(i.state);
  });
}
int zpf_schedule_set(zpf_schedule *s, int64_t background) {
  return zpf::entry_or(-1, [&]() -> int {
    if (!s || (background != 0 && background != 1))
      return -1;
    std::lock_guard<std::mutex> lock(s->job->mutex);
    auto &j = *s->job;
    if ((!j.supported && background) || j.threads.empty())
      return -1;
    // Do not claim a successful transition on partial failure. Foreground remains
    // available to retry restoration; thread exit also restores under this lock.
    bool failed = false;
    for (auto t : j.threads)
      if (policy(t, background ? background_policy : foreground_policy))
        failed = true;
    if (failed && background)
      for (auto t : j.threads)
        if (policy(t, foreground_policy))
          failed = true;
    j.error = failed;
    j.background = background && !failed;
    return failed ? -1 : 0;
  });
}
// Only vendor C/Threads.c is compiled with this name substituted for
// pthread_create. No interposition on Qt, libc, std::thread or unrelated jobs.
int zpf_scheduled_pthread_create(pthread_t *t, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
  if (!current)
    return pthread_create(t, attr, fn, arg);
  Start *data = nullptr;
  try {
    data = new Start{current, fn, arg};
  } catch (...) {
    return zpf::errno_exception();
  }
  int r = pthread_create(t, attr, start, data);
  if (r)
    delete data;
  return r;
}
}
