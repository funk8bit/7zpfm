/*
 * Free-space reads off the window's thread, for every Linux frontend:
 * statvfs and stat on a hung network or FUSE mount block, and must not block
 * the window. One read per path runs at a time, and at most four that
 * started in the last 5 seconds; a read older than that is taken as hung and
 * holds no place, though its path is not read again while it runs. Requests
 * beyond that wait in order; with latest, only the last one waits. A thread
 * that cannot be started ends its read with its reason; memory that runs out,
 * the kernel's for statvfs included, ends 7zpfm at the fatal exit
 * (core/os/fatal_exit.hpp). The frontend gives the read (zpfReadSpace, below)
 * and its own loop's posting.
 */
#ifndef ZPF_LINUX_SPACE_READER_H
#define ZPF_LINUX_SPACE_READER_H

#include "core_text.h"
#include "os_names.h"
#include "../../core/os/fatal_exit.hpp"
#include "../../abi/display/zpfm_display.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// The free space of a path's filesystem. A thread that cannot be started is
// a state of its own.
struct ZpfSpace {
  enum State {
    Unavailable,
    Known,
    NoThread
  } state = Unavailable;
  int64_t available = -1, total = -1;
};

// The free space of the filesystem the core reads for path (zpf_space_path's;
// zpf_space_existing), read where it may block. Never throws: running out of
// memory, statvfs's ENOMEM too (the kernel's, a small allocation outside an
// operation), takes the fatal exit; any other failure is Unavailable.
inline ZpfSpace zpfReadSpace(const std::string &path) noexcept {
  try {
    const std::string at = zpfSizedString(
        [&](char *out, int64_t capacity) { return zpf_space_existing(path.c_str(), out, capacity); });
    struct statvfs info{};
    if (at.empty())
      return {};
    if (zpfStatvfs(at.c_str(), info)) {
      if (errno == ENOMEM)
        zpf::out_of_memory_exit();
      return {};
    }
    const int64_t unit = int64_t(info.f_frsize ? info.f_frsize : info.f_bsize);
    return {ZpfSpace::Known, int64_t(info.f_bavail) * unit, int64_t(info.f_blocks) * unit};
  } catch (const std::bad_alloc &) {
    zpf::out_of_memory_exit();
  } catch (...) {
    return {};
  }
}

class ZpfSpaceReads {
public:
  // A read, on a thread of its own; it never throws.
  using Read = std::function<ZpfSpace(const std::string &path)>;
  // A read's end, on the frontend's thread.
  using Done = std::function<void(const std::string &path, const ZpfSpace &space)>;
  // Runs work on the frontend's thread: post as soon as it can, called from a
  // read's thread (work it cannot post leaves its read taken as hung); after
  // once ms milliseconds have passed.
  using Post = std::function<void(std::function<void()> work)>;
  using After = std::function<void(int64_t ms, std::function<void()> work)>;
  // Milliseconds on a clock that never goes back, read on the frontend's
  // thread: the steady clock's, or a test's own.
  using Clock = std::function<int64_t()>;

  ZpfSpaceReads(bool latest, Read read, Done done, Post post, After after, Clock clock = steadyMs)
      : latest_(latest), read_(std::move(read)), done_(std::move(done)), post_(std::move(post)),
        after_(std::move(after)), clock_(std::move(clock)), started_(clock_()) {
    shared_->reads = this;
  }
  ZpfSpaceReads(const ZpfSpaceReads &) = delete;
  ZpfSpaceReads &operator=(const ZpfSpaceReads &) = delete;
  ~ZpfSpaceReads() {
    std::lock_guard<std::mutex> lock(shared_->mutex);
    shared_->reads = nullptr;
  }
  void request(const std::string &path) {
    if (latest_)
      queue_.clear();
    if (std::find(queue_.begin(), queue_.end(), path) == queue_.end())
      queue_.push_back(path);
    next();
  }

private:
  static constexpr int64_t kHung = 5000;
  // The reads a read's thread and the frontend's posted work may still reach.
  struct Shared {
    std::mutex mutex;
    ZpfSpaceReads *reads = nullptr;
  };
  static int64_t steadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }
  int64_t elapsed() const { return clock_() - started_; }
  int active() const {
    int n = 0;
    for (const auto &running : running_)
      n += elapsed() - running.second < kHung ? 1 : 0;
    return n;
  }
  // Starts what waits and may start; looks again once a read can be taken
  // as hung.
  void next() {
    for (size_t i = 0; i < queue_.size() && active() < 4;) {
      if (running_.count(queue_[i])) {
        ++i;
        continue;
      }
      const std::string path = queue_[i];
      queue_.erase(queue_.begin() + std::ptrdiff_t(i));
      start(path);
    }
    if (!queue_.empty() && !retry_) {
      retry_ = true;
      after_(kHung, [shared = shared_] {
        if (auto *reads = shared->reads) {
          reads->retry_ = false;
          reads->next();
        }
      });
    }
  }
  void start(const std::string &path) {
    running_[path] = elapsed();
    try {
      std::thread([shared = shared_, read = read_, path] {
        const ZpfSpace space = read(path);
        // The result goes to the frontend's thread while the reads are there;
        // one that cannot be posted otherwise than for memory leaves its read
        // taken as hung.
        try {
          std::lock_guard<std::mutex> lock(shared->mutex);
          if (auto *reads = shared->reads)
            reads->post_([shared, path, space] {
              if (auto *reads = shared->reads)
                reads->finished(path, space);
            });
        } catch (const std::bad_alloc &) {
          zpf::out_of_memory_exit();
        } catch (...) {
        }
      }).detach();
    } catch (const std::bad_alloc &) {
      zpf::out_of_memory_exit();
    } catch (const std::exception &) {
      finished(path, {ZpfSpace::NoThread});
    }
  }
  void finished(const std::string &path, const ZpfSpace &space) {
    running_.erase(path);
    done_(path, space);
    next();
  }
  std::shared_ptr<Shared> shared_ = std::make_shared<Shared>();
  const bool latest_;
  Read read_;
  Done done_;
  Post post_;
  After after_;
  Clock clock_;
  const int64_t started_;
  std::unordered_map<std::string, int64_t> running_; // path, when its read started
  std::vector<std::string> queue_;
  bool retry_ = false;
};

#endif
