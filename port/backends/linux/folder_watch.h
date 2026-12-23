/*
 * Auto Refresh on Linux, for every Linux frontend, as 7zFM watches the folder
 * it shows (FSFolder.cpp, FindFirstChangeNotification): its entries being
 * added, removed or renamed, or changing attributes, size or last-write time.
 * One inotify instance per panel: the folder and the folder above it,
 * whatever the folder holds, and in Flat View the subfolders the caller
 * chooses (never one per file), at most kZpfWatchedSubfolders of them. The
 * frontend watches the instance's descriptor in its own loop
 * (watchDescriptor), and says what cannot be watched in its own words
 * (said).
 */
#ifndef ZPF_LINUX_FOLDER_WATCH_H
#define ZPF_LINUX_FOLDER_WATCH_H

#include "core_text.h"
#include "os_names.h"
#include "../../abi/navigation/zpfm_navigation.h"
#include "../../core/os/fatal_exit.hpp"
#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <string>
#include <sys/inotify.h>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// A literal template, which the catalogue extraction reads (context "7zpfm").
#define ZPF_TEXT(source) source

// Subfolders a panel's Flat View, or the expanded folders of its Tree view,
// watches at most: watches are a limit the whole system shares.
constexpr int kZpfWatchedSubfolders = 1000;

// A frontend's words, in the user's language: text gives a template's
// translation, systemError an errno's reason.
struct ZpfWatchWords {
  std::function<std::string(const char *source)> text;
  std::function<std::string(int error)> systemError;
  // source's translation with %1, %2… replaced by values in one pass, as Qt's
  // arg() replaces them.
  std::string operator()(const char *source, std::initializer_list<std::string> values) const {
    const std::string translated = text(source);
    std::string out;
    for (size_t i = 0; i < translated.size(); ++i) {
      const size_t index = i + 1 < translated.size() ? size_t(translated[i + 1] - '1') : values.size();
      if (translated[i] == '%' && index < values.size()) {
        out += values.begin()[index];
        ++i;
      } else
        out += translated[i];
    }
    return out;
  }
};

class ZpfFolderWatch {
public:
  // Paths and entries are the core's text (os_names.h).
  struct Target {
    std::string path;
    // Only events naming this entry count; empty: every event of the watch.
    std::string entry;
    // A subfolder of a Flat View: watched only as a folder, never through a
    // symbolic link.
    bool inside = false;
    bool operator==(const Target &other) const {
      return path == other.path && entry == other.entry && inside == other.inside;
    }
    bool operator!=(const Target &other) const { return !(*this == other); }
  };
  struct Failure {
    int target; // its index in the targets
    std::string path;
    int error;
    bool instance; // the inotify instance itself could not be created
  };
  // The registration boundary, replaceable by tests: path is text.
  std::function<int(int, const char *, uint32_t)> addWatch = [](int fd, const char *path, uint32_t mask) {
    return zpfInotifyAddWatch(fd, path, mask);
  };
  // Called with 0 when an event counts, or with errno when reading fails.
  std::function<void(int)> changed;
  // The frontend's own watch of the instance, in its loop: called with the
  // instance's descriptor when one opens, to be watched for reading, read()
  // called each time it can be read; with -1 when it is watched no more
  // (closed, or reading it failed). Not called when the watch is destroyed.
  std::function<void(int)> watchDescriptor;

  ZpfFolderWatch() = default;
  ZpfFolderWatch(const ZpfFolderWatch &) = delete;
  ZpfFolderWatch &operator=(const ZpfFolderWatch &) = delete;
  ~ZpfFolderWatch() {
    if (fd_ >= 0)
      ::close(fd_);
  }

  int count() const {
    int n = 0;
    for (const auto &watch : watches_)
      n += watch.wd >= 0;
    return n;
  }

  void clear() {
    if (fd_ >= 0) {
      if (watchDescriptor)
        watchDescriptor(-1);
      ::close(fd_);
    }
    fd_ = -1;
    targets_.clear();
    watches_.clear();
    byWd_.clear();
    broken_ = false;
  }

  // Keeps the instance while the first target (the location) is the same,
  // so nothing that happens meanwhile is missed; otherwise the old instance
  // closes before a new one opens. Watches of paths no longer targeted are
  // removed first. Each path is then watched again: the inode it names keeps
  // its watch, and a path that now names another one (a folder made again
  // while the old one is still open, a symbolic link pointed elsewhere) moves
  // the watch there. True when the instance was replaced; failures lists each
  // target that is not watched, added each one watched only from now on.
  // What is watched now, as set last.
  const std::vector<Target> &targets() const { return targets_; }
  bool set(const std::vector<Target> &targets, std::vector<Failure> *failures, std::vector<int> *added) {
    bool replaced = false;
    if (fd_ < 0 || broken_ || targets.empty() || targets_.empty() || targets.front() != targets_.front()) {
      clear();
      replaced = true;
      fd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
      if (fd_ < 0) {
        const int error = errno;
        failures->push_back({0, targets.empty() ? std::string() : targets.front().path, error, true});
        return true;
      }
      if (watchDescriptor)
        watchDescriptor(fd_);
    }
    std::unordered_set<std::string> paths;
    for (const auto &target : targets)
      paths.insert(target.path);
    // Events still queued for a removed watch match nothing.
    std::unordered_set<int> previous;
    for (size_t i = 0; i < watches_.size(); ++i) {
      if (watches_[i].wd < 0)
        continue;
      if (paths.count(targets_[i].path))
        previous.insert(watches_[i].wd);
      else
        inotify_rm_watch(fd_, watches_[i].wd);
    }
    std::vector<Watch> next;
    next.reserve(targets.size());
    std::unordered_set<int> used;
    for (size_t i = 0; i < targets.size(); ++i) {
      const uint32_t mask = kEvents | (targets[i].inside ? IN_ONLYDIR | IN_DONT_FOLLOW : 0);
      const int wd = addWatch(fd_, targets[i].path.c_str(), mask);
      const int error = errno;
      if (wd < 0) {
        failures->push_back({int(i), targets[i].path, error, false});
      } else {
        used.insert(wd);
        if (!previous.count(wd))
          added->push_back(int(i));
      }
      // Compared with the names events give: the system's bytes.
      next.push_back({wd, zpfNative(targets[i].entry.c_str())});
    }
    for (const int wd : previous)
      if (!used.count(wd))
        inotify_rm_watch(fd_, wd);
    targets_ = targets;
    watches_ = std::move(next);
    byWd_.clear();
    for (size_t i = 0; i < watches_.size(); ++i)
      if (watches_[i].wd >= 0)
        byWd_.emplace(watches_[i].wd, int(i));
    return replaced;
  }

  // What Auto Refresh watches for the folder route shows, or for the one
  // request will show (zpf_route_watch): the location, then the folder above
  // it for the location's own name. Nothing, with ZPFM_OK, where nothing is
  // to be watched (Volumes); the query's failure otherwise, with nothing,
  // for the frontend to say. The targets are two paths on disk: memory that
  // runs out for them ends 7zpfm at the fatal exit (core/os/fatal_exit.hpp).
  static int64_t targetsOf(const ZpfRoute *route, const ZpfRouteRequest *request,
                           std::vector<Target> *targets) {
    try {
      targets->clear();
      std::string parts[3];
      for (int64_t part = ZPF_REFRESH_WATCH_PATH; part <= ZPF_REFRESH_WATCH_PARENT; ++part) {
        int64_t read = ZPFM_OK;
        parts[part] = zpfSizedString(
            [&](char *out, int64_t capacity) { return zpf_route_watch(route, request, part, out, capacity); },
            &read);
        if (read == ZPFM_ERR_NO_MEM)
          zpf::out_of_memory_exit();
        if (read != ZPFM_OK)
          return read == ZPFM_ERR_NOT_SUPPORTED ? ZPFM_OK : read;
      }
      if (parts[ZPF_REFRESH_WATCH_PATH].empty())
        return ZPFM_OK;
      targets->push_back({parts[ZPF_REFRESH_WATCH_PATH], parts[ZPF_REFRESH_WATCH_ENTRY]});
      const auto &path = parts[ZPF_REFRESH_WATCH_PATH];
      if (!parts[ZPF_REFRESH_WATCH_PARENT].empty())
        targets->push_back({parts[ZPF_REFRESH_WATCH_PARENT], path.substr(path.rfind('/') + 1)});
      return ZPFM_OK;
    } catch (const std::bad_alloc &) {
      zpf::out_of_memory_exit();
    }
  }

  // Reads what the descriptor holds: the frontend calls it when it can be
  // read.
  void read() {
    // Room for several events with the longest name.
    alignas(inotify_event) char buffer[4 * (sizeof(inotify_event) + NAME_MAX + 1)];
    bool counted = false;
    for (;;) {
      const auto size = ::read(fd_, buffer, sizeof buffer);
      if (size < 0 && errno == EINTR)
        continue;
      if (size < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        const int error = errno;
        broken_ = true;
        if (watchDescriptor)
          watchDescriptor(-1);
        if (changed)
          changed(error);
        return;
      }
      if (size <= 0)
        break;
      for (ssize_t at = 0; at + ssize_t(sizeof(inotify_event)) <= size;) {
        inotify_event event;
        std::memcpy(&event, buffer + at, sizeof event);
        const char *name = buffer + at + sizeof event;
        at += ssize_t(sizeof event + event.len);
        counted |= counts(event, name);
      }
    }
    if (counted && changed)
      changed(0);
  }

  // That Auto Refresh cannot watch PATH, for REASON, and the Refresh key: the
  // core's sentence (zpf_frontend_text) in words' catalogue.
  static std::string cannotWatch(const std::string &path, const std::string &reason,
                                 const ZpfWatchWords &words) {
    struct Lookup {
      const ZpfWatchWords &words;
      std::string copy;
    } lookup{words, {}};
    // Words that cannot be made are out of memory, which the core's barrier
    // classifies, as for Qt's own lookup.
    const ZpfTextLookup text = [](void *user, const char *source, const char *) -> const char * {
      auto &said = *static_cast<Lookup *>(user);
      said.copy = said.words.text(source);
      return said.copy.c_str();
    };
    return zpfCoreString(text, &lookup, zpf_frontend_text, ZPF_FRONTEND_TEXT_WATCH, path.c_str(),
                         reason.c_str());
  }
  // Why a target is not watched: inotify's limits by their settings, or the
  // system's reason.
  static std::string reason(const Failure &failure, const ZpfWatchWords &words) {
    if (failure.instance && failure.error == EMFILE)
      return words.text(ZPF_TEXT(
          "The limit on open files or inotify instances (fs.inotify.max_user_instances) was reached"));
    if (!failure.instance && failure.error == ENOSPC)
      return words.text(ZPF_TEXT("The limit on inotify watches (fs.inotify.max_user_watches) was reached"));
    return words.systemError(failure.error);
  }
  // What a frontend says once set() was given targets and gave failures.
  // warning: the location that is not watched; then why its subfolders could
  // not be listed (unlisted, the engine's words; empty when they were); then
  // the subfolders not watched for want of watches. The parent's watch adds
  // what 7zFM does not watch; without it the location is still watched as
  // 7zFM watches its folder, so its failure is not told. A subfolder is told
  // only for want of watches: one that cannot be read has no listed contents,
  // and one that has gone or was replaced is seen through the folder that
  // holds it. notice: the subfolders past the limit. subfolders: how many the
  // listing named; tree: they are Tree view's expanded folders.
  struct Said {
    std::string warning, notice;
  };
  static Said said(const std::vector<Target> &targets, const std::vector<Failure> &failures, int subfolders,
                   bool tree, const std::string &unlisted, const ZpfWatchWords &words) {
    std::vector<std::string> notices;
    int unwatched = 0;
    const Failure *limit = nullptr;
    for (const auto &failure : failures) {
      if (failure.target == 0) {
        notices.push_back(cannotWatch(failure.path, reason(failure, words), words));
      } else if (targets[size_t(failure.target)].inside &&
                 (failure.error == ENOSPC || failure.error == ENOMEM)) {
        ++unwatched;
        if (!limit)
          limit = &failure;
      }
    }
    if (!unlisted.empty() && !targets.empty())
      notices.push_back(cannotWatch(targets.front().path, unlisted, words));
    const int watched = std::min(subfolders, kZpfWatchedSubfolders);
    if (limit) {
      const char *text =
          tree
              ? ZPF_TEXT(
                    "Auto Refresh cannot watch %1 of the %2 expanded folders in this Tree View: %3. Use Ctrl+R.")
              : ZPF_TEXT(
                    "Auto Refresh cannot watch %1 of the %2 subfolders in this Flat View: %3. Use Ctrl+R.");
      notices.push_back(
          words(text, {std::to_string(unwatched), std::to_string(watched), reason(*limit, words)}));
    }
    Said out;
    for (const auto &notice : notices)
      out.warning += (out.warning.empty() ? "" : " ") + notice;
    if (subfolders > kZpfWatchedSubfolders) {
      const char *text =
          tree
              ? ZPF_TEXT(
                    "Auto Refresh watches %1 of the %2 expanded folders in this Tree View; use Ctrl+R for the others.")
              : ZPF_TEXT(
                    "Auto Refresh watches %1 of the %2 subfolders in this Flat View; use Ctrl+R for the others.");
      out.notice = words(text, {std::to_string(kZpfWatchedSubfolders), std::to_string(subfolders)});
    }
    return out;
  }

private:
  // As 7zFM's notification, without names that are gone (a temporary file
  // that was unlinked, or made without a name, while it is written).
  static constexpr uint32_t kEvents = IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_ATTRIB |
                                      IN_MODIFY | IN_CLOSE_WRITE | IN_DELETE_SELF | IN_MOVE_SELF |
                                      IN_EXCL_UNLINK;
  struct Watch {
    int wd;
    std::string entry;
  };
  int fd_ = -1;
  bool broken_ = false; // reading failed: a new instance at the next set
  std::vector<Target> targets_;
  std::vector<Watch> watches_;
  std::unordered_multimap<int, int> byWd_; // watch descriptor -> its watches

  bool counts(const inotify_event &event, const char *name) {
    if (event.mask & IN_Q_OVERFLOW)
      return true; // events were lost
    bool counted = false;
    const auto range = byWd_.equal_range(event.wd);
    for (auto it = range.first; it != range.second; ++it) {
      const auto &watch = watches_[size_t(it->second)];
      // The watched folder or file itself removed, moved or unmounted.
      if (event.mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT)) {
        counted = true;
      } else if (watch.entry.empty() || (event.len && watch.entry == name)) {
        counted = true;
      }
    }
    return counted;
  }
};

#endif
