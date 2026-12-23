#include "../os/os_edge.hpp"
#include "../os/native_stat.hpp"
// Internal POSIX read-source snapshot. Separate from the regular-file-only
// mutation guard: accepting a link for reads must not enable writes through it.
#pragma once
#include <cerrno>
#include <deque>
#include <filesystem>
#include <map>
#include <string>
#include <sys/stat.h>

struct ZpfReadSourceIdentity {
  struct Stamp {
    struct stat info{};
    bool absent = false;
    bool read(const std::string &p) {
      if (!zpf::os::lstat(p.c_str(), &info)) {
        absent = false;
        return true;
      }
      absent = errno == ENOENT;
      return absent; // Other errors cannot prove absence.
    }
    bool same(const Stamp &other) const {
      if (absent || other.absent)
        return absent == other.absent;
      const auto &a = info;
      const auto &b = other.info;
      if (a.st_dev != b.st_dev || a.st_ino != b.st_ino || a.st_mode != b.st_mode)
        return false;
      // Creating unrelated siblings changes directory times/size, not resolution.
      if (S_ISDIR(a.st_mode))
        return true;
      return a.st_size == b.st_size && zpf::stat_mtime(a).tv_sec == zpf::stat_mtime(b).tv_sec &&
             zpf::stat_mtime(a).tv_nsec == zpf::stat_mtime(b).tv_nsec &&
             zpf::stat_ctime(a).tv_sec == zpf::stat_ctime(b).tv_sec &&
             zpf::stat_ctime(a).tv_nsec == zpf::stat_ctime(b).tv_nsec;
    }
  };
  std::string path;
  // The file path resolves to through any folder links, as captured: its stamp
  // is entries[physical], and a change is published there.
  std::string physical;
  std::map<std::string, Stamp> entries;

  // A stamp read while observing: out of memory (ENOMEM, a converted name's
  // included) is thrown, as the observation's own allocations throw, never
  // taken for a path that does not resolve.
  static bool observed(Stamp &now, const std::string &p) {
    if (now.read(p))
      return true;
    if (errno == ENOMEM)
      throw std::bad_alloc();
    return false;
  }
  bool remember(const std::filesystem::path &p, Stamp &now) {
    const auto key = p.string();
    if (!observed(now, key))
      return false;
    const auto inserted = entries.emplace(key, now);
    return inserted.second || inserted.first->second.same(now);
  }
  // Resolve one component at a time, retaining each link and its referent chain.
  // Do not lexically collapse '..' across a symlink. Optional volume probes
  // follow a final link, as GetStream follows it.
  bool observe(const std::string &p, bool followFinal, bool requireRegular, std::string *final = nullptr) {
    namespace fs = std::filesystem;
    const fs::path input(p);
    if (!input.is_absolute())
      return false;
    std::deque<fs::path> pending;
    for (const auto &part : input.relative_path())
      pending.push_back(part);
    fs::path resolved = "/";
    Stamp root;
    if (!remember(resolved, root) || root.absent)
      return false;
    unsigned links = 0;
    while (!pending.empty()) {
      auto part = pending.front();
      pending.pop_front();
      if (part.empty() || part == ".")
        continue;
      if (part == "..") {
        resolved = resolved.parent_path();
        continue;
      }
      const auto next = resolved / part;
      Stamp now;
      if (!remember(next, now))
        return false;
      if (now.absent)
        return !requireRegular;
      if (S_ISLNK(now.info.st_mode) && (followFinal || !pending.empty())) {
        if (++links > 40)
          return false;
        std::error_code ec;
        const auto target = zpf::os::read_symlink(next, ec);
        zpf::os::ends_on_out_of_memory(ec);
        Stamp after;
        if (ec || !observed(after, next.string()) || !now.same(after))
          return false;
        if (target.is_absolute())
          resolved = "/";
        auto parts = target.relative_path();
        // prepend without reversing the order of the link target
        auto end = parts.end();
        while (end != parts.begin())
          pending.push_front(*--end);
        continue;
      }
      resolved = next;
      if (pending.empty()) {
        if (final)
          *final = resolved.string();
        return !requireRegular || S_ISREG(now.info.st_mode);
      }
      if (!S_ISDIR(now.info.st_mode))
        return false;
    }
    return !requireRegular;
  }
  bool capture(const std::string &p) {
    path = p;
    physical.clear();
    entries.clear();
    if (!observe(p, true, true, &physical))
      return false;
    const int64_t now = check();
    if (now == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    return now == ZPFM_OK;
  }
  bool probe(const std::string &p) { return observe(p, true, false); }
  // OK while every path observed is as it was; CHANGED when one is not, or
  // cannot be examined; NO_MEM when memory runs out examining one (ENOMEM, a
  // converted name's included), which is never said as a change.
  int64_t check() const noexcept {
    if (path.empty() || entries.empty())
      return ZPFM_ERR_CHANGED;
    for (const auto &entry : entries) {
      Stamp now;
      if (!now.read(entry.first))
        return errno == ENOMEM ? ZPFM_ERR_NO_MEM : ZPFM_ERR_CHANGED;
      if (!entry.second.same(now))
        return ZPFM_ERR_CHANGED;
    }
    return ZPFM_OK;
  }
  bool unchanged() const { return check() == ZPFM_OK; }
};
