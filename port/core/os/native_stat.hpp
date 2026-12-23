// Internal native timestamp access; no OS types cross the flat-C boundary.
#pragma once
#include "os_edge.hpp"
#include <cerrno>
#include <fcntl.h>
#include <new>
#include <sys/stat.h>

namespace zpf {
#ifdef __APPLE__
#define ZPF_STAT_FIELD(name) name##espec
#else
#define ZPF_STAT_FIELD(name) name
#endif
#define ZPF_STAT_ACCESSOR(name, field)                                                                       \
  inline const timespec &name(const struct stat &s) {                                                        \
    return s.ZPF_STAT_FIELD(field);                                                                          \
  }                                                                                                          \
  inline timespec &name(struct stat &s) {                                                                    \
    return s.ZPF_STAT_FIELD(field);                                                                          \
  }
ZPF_STAT_ACCESSOR(stat_atime, st_atim)
ZPF_STAT_ACCESSOR(stat_mtime, st_mtim)
ZPF_STAT_ACCESSOR(stat_ctime, st_ctim)
#undef ZPF_STAT_ACCESSOR
#undef ZPF_STAT_FIELD

// A link is taken as itself, or with follow as what it leads to. path is
// text (os_edge.hpp). False for an item the system gives no birth time for or
// cannot examine; out of memory (ENOMEM, a converted name's included) is
// thrown instead: it ends the operation that asks.
inline bool path_birthtime(const char *path, timespec &time, bool follow = false) {
#ifdef __APPLE__
  struct stat s{};
  if (follow ? os::stat(path, &s) : os::lstat(path, &s)) {
    if (errno == ENOMEM)
      throw std::bad_alloc();
    return false;
  }
  time = s.st_birthtimespec;
  return true;
#elif defined(__linux__)
  struct statx s{};
  if (os::statx(AT_FDCWD, path, follow ? 0 : AT_SYMLINK_NOFOLLOW, STATX_BTIME, &s)) {
    if (errno == ENOMEM)
      throw std::bad_alloc();
    return false;
  }
  if (!(s.stx_mask & STATX_BTIME))
    return false;
  time = {s.stx_btime.tv_sec, s.stx_btime.tv_nsec};
  return true;
#else
  (void)path;
  (void)time;
  (void)follow;
  return false;
#endif
}

inline bool fd_birthtime(int fd, timespec &time) {
#ifdef __APPLE__
  struct stat s{};
  if (::fstat(fd, &s))
    return false;
  time = s.st_birthtimespec;
  return true;
#elif defined(__linux__)
  struct statx s{};
  if (os::statx(fd, "", AT_EMPTY_PATH, STATX_BTIME, &s) || !(s.stx_mask & STATX_BTIME))
    return false;
  time = {s.stx_btime.tv_sec, s.stx_btime.tv_nsec};
  return true;
#else
  (void)fd;
  (void)time;
  return false;
#endif
}
} // namespace zpf
