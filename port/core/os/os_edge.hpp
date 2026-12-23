// The operating system's edge for file names and paths.
//
// Inside 7zpfm a name or a path is text: UTF-8, the form of upstream's
// UString. The C interface and both frontends see text only. A Linux name is
// bytes and need not be UTF-8: upstream gives each byte that does not start a
// UTF-8 character its escape character, U+EF80 + (byte - 0x80), and a name
// holding one of U+EF80..U+EFFF itself three escapes, one per byte
// (CPP/Common/UTFConvert.cpp, MY_UTF8_RAW_NON_UTF8_SUPPORTED), so every name
// has one text and the text gives the name back. macOS names are UTF-8 (APFS
// refuses others); upstream's macOS mapping escapes a byte that is not UTF-8
// and leaves escape characters as they are.
//
// Text becomes the system's bytes, and the system's bytes text, only here,
// exactly as upstream's us2fs and fs2us map them on this platform. Port code
// calls the system's path functions, std::filesystem's, getenv and readdir
// through zpf::os; the os_edge_check test fails on a call made anywhere else.
// ustring_text.hpp holds the same edge for upstream's strings.
//
// Self-contained (no engine code): a source the Qt dialogs compile alone may
// use it. A wrapper fails as the call it wraps does; a copy it cannot make
// fails with ENOMEM.
#pragma once
#include "system_result.hpp"
#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <pwd.h>
#include <spawn.h>
#include <string>
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <type_traits>
#include <unistd.h>
#include <utime.h>
#include <vector>
#ifdef __APPLE__
#include <sys/xattr.h>
#else
#include <cstdio>
#include <sys/inotify.h>
#include <sys/syscall.h>
#endif

namespace zpf::os {
#ifdef __APPLE__
constexpr bool kRawNames = false;
#else
constexpr bool kRawNames = true; // upstream's MY_UTF8_RAW_NON_UTF8_SUPPORTED
#endif

// The length of the UTF-8 character at s, n bytes available, as upstream's
// decoder takes one (Utf8_To_Utf16 with Z7_UTF_FLAG_FROM_UTF8_SURROGATE_ERROR):
// no overlong form, no surrogate, nothing past U+10FFFF. 0 when s starts none.
inline size_t utf8_char(const unsigned char *s, size_t n) noexcept {
  const unsigned c = s[0];
  if (c < 0x80)
    return 1;
  if (c < 0xc2 || c >= 0xf5)
    return 0;
  const size_t length = c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
  if (n < length)
    return 0;
  for (size_t i = 1; i < length; ++i)
    if ((s[i] & 0xc0) != 0x80)
      return 0;
  if ((c == 0xe0 && s[1] < 0xa0) || (c == 0xed && s[1] >= 0xa0) || (c == 0xf0 && s[1] < 0x90) ||
      (c == 0xf4 && s[1] >= 0x90))
    return 0;
  return length;
}

// Whether s (a valid character of three bytes) is an escape character.
inline bool escape_char(const unsigned char *s) noexcept {
  return s[0] == 0xee && (s[1] == 0xbe || s[1] == 0xbf);
}

// The text of the system's bytes s (n of them, no NUL), in pieces handed to
// put(const char *, size_t): upstream's fs2us, then UTF-8. Only bytes at or
// past 0x80 can change.
template <class Put> void each_text(const char *s, size_t n, Put put) {
  const auto *b = reinterpret_cast<const unsigned char *>(s);
  for (size_t i = 0; i < n;) {
    const size_t length = utf8_char(b + i, n - i);
    if (length && !(kRawNames && length == 3 && escape_char(b + i))) {
      put(s + i, length);
      i += length;
      continue;
    }
    const unsigned byte = b[i++];
    const char escape[] = {'\xee', static_cast<char>(byte < 0xc0 ? 0xbe : 0xbf),
                           static_cast<char>(0x80 | (byte & 0x3f))};
    put(escape, 3);
  }
}
inline void append_text(const char *s, size_t n, std::string &out) {
  each_text(s, n, [&](const char *piece, size_t size) { out.append(piece, size); });
}

// Whether the system's bytes s are their own text (append_text would copy
// them): valid UTF-8 and, on Linux, no escape character.
inline bool own_text(const char *s, size_t n) noexcept {
  const auto *b = reinterpret_cast<const unsigned char *>(s);
  for (size_t i = 0; i < n;) {
    if (b[i] < 0x80) {
      ++i;
      continue;
    }
    const size_t length = utf8_char(b + i, n - i);
    if (!length || (kRawNames && length == 3 && escape_char(b + i)))
      return false;
    i += length;
  }
  return true;
}

// The system's bytes for text s (n bytes): upstream's us2fs of its UString.
// On Linux each escape character becomes its byte; on macOS nothing changes.
// The bytes are written to out (room for n bytes); returns how many.
inline size_t write_native(const char *s, size_t n, char *out) noexcept {
  const auto *b = reinterpret_cast<const unsigned char *>(s);
  size_t written = 0;
  for (size_t i = 0; i < n;) {
    if (kRawNames && b[i] == 0xee && n - i >= 3 && escape_char(b + i) && (b[i + 2] & 0xc0) == 0x80) {
      out[written++] = static_cast<char>(0x80 + ((b[i + 1] & 1) << 6) + (b[i + 2] & 0x3f));
      i += 3;
    } else
      out[written++] = s[i++];
  }
  return written;
}

// Whether text s is its own bytes (write_native would copy it).
inline bool own_native(const char *s, size_t n) noexcept {
  if (!kRawNames)
    return true;
  for (const char *at = s; (at = static_cast<const char *>(std::memchr(at, '\xee', n - size_t(at - s))));) {
    if (n - size_t(at - s) >= 3 && escape_char(reinterpret_cast<const unsigned char *>(at)) &&
        (static_cast<unsigned char>(at[2]) & 0xc0) == 0x80)
      return false;
    ++at;
  }
  return true;
}

// The text of the system's bytes (a name or path it gave). Throws
// std::bad_alloc as any std::string.
inline std::string text(const char *s, size_t n) {
  if (own_text(s, n))
    return std::string(s, n);
  std::string out;
  out.reserve(n * 3);
  append_text(s, n, out);
  return out;
}
inline std::string text(const char *s) {
  return s ? text(s, std::strlen(s)) : std::string();
}
inline std::string text(const std::string &s) {
  return text(s.data(), s.size());
}
// The same written over out, keeping its room: nothing is allocated once the
// text fits. Throws std::bad_alloc as text.
inline void assign_text(const char *s, size_t n, std::string &out) {
  if (own_text(s, n)) {
    out.assign(s, n);
    return;
  }
  out.clear();
  append_text(s, n, out);
}

// The system's bytes of a text. Throws std::bad_alloc.
inline std::string native(const std::string &s) {
  if (own_native(s.data(), s.size()))
    return s;
  std::string out(s.size(), '\0');
  out.resize(write_native(s.data(), s.size(), out.data()));
  return out;
}

inline std::string native(const char *s) {
  return native(std::string(s ? s : ""));
}

// A text's bytes for one call to the system: the text itself when nothing
// changes (no copy), else a converted copy. False, with errno ENOMEM, when
// the copy cannot be made. A null text stays null.
class Native {
public:
  explicit Native(const char *s) noexcept : p_(s) {
    if (!s)
      return;
    const size_t n = std::strlen(s);
    if (own_native(s, n))
      return;
    try {
      copy_.resize(n);
      copy_.resize(write_native(s, n, copy_.data()));
      p_ = copy_.c_str();
    } catch (...) {
      ok_ = false;
      p_ = nullptr;
      errno = zpf::errno_exception();
    }
  }
  explicit Native(const std::string &s) noexcept : Native(s.c_str()) {}
  Native(const Native &) = delete;
  Native &operator=(const Native &) = delete;
  explicit operator bool() const noexcept { return ok_; }
  const char *c_str() const noexcept { return p_; }

private:
  std::string copy_;
  const char *p_;
  bool ok_ = true;
};

// Paths of any length. The system refuses a whole path of PATH_MAX bytes or
// more (1,024 on macOS, 4,096 on Linux), and one its links make that long,
// with ENAMETOOLONG; it takes any depth one folder at a time. A call it
// refuses for that is made again so: the path's folders opened in parts
// shorter than PATH_MAX, each relative to the one before (the system resolves
// each part as it resolves a whole path: links on the way are followed), and
// the call made relative to the last folder on the last name, so that its own
// flags (O_NOFOLLOW, AT_SYMLINK_NOFOLLOW) mean what they mean for a short
// path. Upstream's Windows build retries such calls with super paths;
// vendor_os.h routes upstream's POSIX calls here. A walk holds at most two
// descriptors, and its call one (a call on two paths holds three); a part
// that cannot be opened fails the call with the system's reason for it.
// A path holds at most kMaxNames names, as upstream's own listing names a
// folder deeper than 1,024 levels [LONG_PATH]: past that a call fails "file
// name too long", however short the path. The bound keeps the work below a
// path, and the depth of the folder walks that follow it (copies,
// extraction, hashing), within what an operation's thread has (an archive
// can name a path of thousands of folders in a few bytes each).
namespace sys {

// A folder that can be searched, opened in dir: for reading where it can be,
// else for search only where the system can (a write-only drop folder on the
// way), as folder_walk.hpp's open_folder opens one.
inline int open_search(int dir, const char *name) noexcept {
  const int fd = ::openat(dir, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd >= 0 || errno != EACCES)
    return fd;
#if defined(O_PATH)
  return ::openat(dir, name, O_PATH | O_DIRECTORY | O_CLOEXEC);
#elif defined(O_SEARCH)
  const int search = ::openat(dir, name, O_SEARCH | O_DIRECTORY | O_CLOEXEC);
  if (search < 0 && (errno == EINVAL || errno == ENOTSUP))
    errno = EACCES; // a system without search-only opens says no as before
  return search;
#else
  return fd;
#endif
}

// Closes a descriptor without changing errno, which the call before it set.
inline void close_keeping(int fd) noexcept {
  const int error = errno;
  ::close(fd);
  errno = error;
}

constexpr size_t kMaxNames = 1024;
inline bool deep(const char *path) noexcept {
  size_t names = 0;
  for (const char *c = path; *c; ++c)
    names += *c != '/' && (c == path || c[-1] == '/');
  return names > kMaxNames;
}

// The folder and the name a long path's call is made with: path's folders
// opened, relative to dir (or from the root, for an absolute path), and its
// last name, any '/' after it kept (a folder's). False, with errno, when a
// folder could not be opened, or the path holds more than kMaxNames names. A
// path of one name has nothing to open: the system says why it is too long.
// Nothing is allocated, so a walk cannot run out of memory where a short
// path's call could not: each part is copied into a buffer of PATH_MAX bytes
// held only while the walk runs.
class Reach {
public:
  Reach(int dir, const char *path) noexcept : dir_(dir), name_(path) {
    size_t end = std::strlen(path);
    while (end > 1 && path[end - 1] == '/')
      --end;
    size_t last = end;
    while (last && path[last - 1] != '/')
      --last;
    if (deep(path)) {
      errno = ENAMETOOLONG;
      fail();
      return;
    }
    if (!last)
      return;
    name_ = path + last;
    size_t at = 0;
    if (path[0] == '/') {
      if (!enter("/"))
        return;
      at = 1;
    }
    char part[PATH_MAX];
    while (at < last) {
      while (at < last && path[at] == '/')
        ++at;
      if (at == last)
        break;
      // The longest run of whole names that the system takes at once.
      size_t cut = last - at;
      if (cut >= PATH_MAX) {
        cut = PATH_MAX - 1;
        while (cut && path[at + cut - 1] != '/')
          --cut;
        if (!cut) {
          errno = ENAMETOOLONG;
          fail();
          return;
        }
      }
      std::memcpy(part, path + at, cut);
      part[cut] = '\0';
      if (!enter(part, true) && !(ok_ && byName(part)))
        return;
      at += cut;
    }
  }
  ~Reach() {
    if (owned_ >= 0)
      close_keeping(owned_);
  }
  Reach(const Reach &) = delete;
  Reach &operator=(const Reach &) = delete;
  explicit operator bool() const noexcept { return ok_; }
  int dir() const noexcept { return dir_; }
  const char *name() const noexcept { return name_; }

private:
  // With retry, a part the system finds too long (a link on the way whose
  // target makes it so: macOS folds a target into the rest of the part) is
  // left for byName and the walk stays where it is.
  bool enter(const char *part, bool retry = false) noexcept {
    const int next = open_search(dir_, part);
    if (next < 0) {
      if (!retry || errno != ENAMETOOLONG || !std::strchr(part, '/'))
        fail();
      return false;
    }
    if (owned_ >= 0)
      ::close(owned_);
    owned_ = dir_ = next;
    return true;
  }
  // The part one name at a time.
  bool byName(char *part) noexcept {
    for (char *name = part; *name;) {
      char *slash = std::strchr(name, '/');
      if (slash)
        *slash = '\0';
      if (*name && !enter(name))
        return false;
      if (!slash)
        break;
      name = slash + 1;
    }
    return true;
  }
  void fail() noexcept {
    if (owned_ >= 0)
      close_keeping(owned_);
    owned_ = -1;
    ok_ = false;
  }
  int dir_;
  const char *name_;
  int owned_ = -1;
  bool ok_ = true;
};

// Whether the system is given a path whole: one of PATH_MAX or more is not
// tried first, and one of more than kMaxNames names goes to the walk, which
// refuses it.
inline bool whole(const char *path) noexcept {
  return std::strlen(path) < PATH_MAX && !deep(path);
}
inline bool too_long(long long result) noexcept {
  return result < 0 && errno == ENAMETOOLONG;
}
// call(dir, name) on a path relative to dir, of any length: an int result,
// -1 with errno on failure.
template <class Call> inline auto at_any(int dir, const char *path, Call call) noexcept {
  if (whole(path)) {
    const auto result = call(dir, path);
    if (!too_long(result))
      return result;
  }
  const Reach reach(dir, path);
  return reach ? call(reach.dir(), reach.name()) : decltype(call(dir, path))(-1);
}
// The same for a call on two paths (a rename, a link).
template <class Call>
inline int at_any(int fromDir, const char *from, int toDir, const char *to, Call call) noexcept {
  if (whole(from) && whole(to)) {
    const int result = call(fromDir, from, toDir, to);
    if (!too_long(result))
      return result;
  }
  const Reach a(fromDir, from);
  if (!a)
    return -1;
  const Reach b(toDir, to);
  return b ? call(a.dir(), a.name(), b.dir(), b.name()) : -1;
}

inline int openat(int dir, const char *name, int flags, mode_t mode = 0) noexcept {
  // A walk follows links on the way: a call that must follow none, or stay
  // beneath dir, is made whole only.
#ifdef O_NOFOLLOW_ANY
  if (flags & O_NOFOLLOW_ANY)
    return ::openat(dir, name, flags, mode);
#endif
#ifdef O_RESOLVE_BENEATH
  if (flags & O_RESOLVE_BENEATH)
    return ::openat(dir, name, flags, mode);
#endif
  return at_any(dir, name, [&](int d, const char *n) { return ::openat(d, n, flags, mode); });
}
inline int open(const char *path, int flags, mode_t mode = 0) noexcept {
  return sys::openat(AT_FDCWD, path, flags, mode);
}
inline int fstatat(int dir, const char *name, struct stat *st, int flags) noexcept {
#ifdef AT_SYMLINK_NOFOLLOW_ANY
  if (flags & AT_SYMLINK_NOFOLLOW_ANY)
    return ::fstatat(dir, name, st, flags);
#endif
  return at_any(dir, name, [&](int d, const char *n) { return ::fstatat(d, n, st, flags); });
}
inline int stat(const char *path, struct stat *st) noexcept {
  return sys::fstatat(AT_FDCWD, path, st, 0);
}
inline int lstat(const char *path, struct stat *st) noexcept {
  return sys::fstatat(AT_FDCWD, path, st, AT_SYMLINK_NOFOLLOW);
}
#ifdef __linux__
inline int statx(int dir, const char *name, int flags, unsigned mask, struct statx *st) noexcept {
  return at_any(dir, name, [&](int d, const char *n) { return ::statx(d, n, flags, mask, st); });
}
#endif
inline int mkdirat(int dir, const char *name, mode_t mode) noexcept {
  return at_any(dir, name, [&](int d, const char *n) { return ::mkdirat(d, n, mode); });
}
inline int mkdir(const char *path, mode_t mode) noexcept {
  return sys::mkdirat(AT_FDCWD, path, mode);
}
inline int renameat(int fromDir, const char *from, int toDir, const char *to) noexcept {
  return at_any(fromDir, from, toDir, to,
                [](int a, const char *x, int b, const char *y) { return ::renameat(a, x, b, y); });
}
inline int rename(const char *from, const char *to) noexcept {
  return sys::renameat(AT_FDCWD, from, AT_FDCWD, to);
}
inline int renameat_exclusive(int fromDir, const char *from, int toDir, const char *to) noexcept {
  return at_any(fromDir, from, toDir, to, [](int a, const char *x, int b, const char *y) {
#ifdef __APPLE__
    return ::renameatx_np(a, x, b, y, RENAME_EXCL);
#else
    return ::syscall(SYS_renameat2, a, x, b, y, 1) ? -1 : 0;
#endif
  });
}
inline int unlinkat(int dir, const char *name, int flags) noexcept {
  return at_any(dir, name, [&](int d, const char *n) { return ::unlinkat(d, n, flags); });
}
inline int unlink(const char *path) noexcept {
  return sys::unlinkat(AT_FDCWD, path, 0);
}
inline int rmdir(const char *path) noexcept {
  return sys::unlinkat(AT_FDCWD, path, AT_REMOVEDIR);
}
// As the C library's remove: a file is unlinked, a folder removed.
inline int remove(const char *path) noexcept {
  struct stat st{};
  if (sys::lstat(path, &st))
    return -1;
  return sys::unlinkat(AT_FDCWD, path, S_ISDIR(st.st_mode) ? AT_REMOVEDIR : 0);
}
inline int linkat(int fromDir, const char *from, int toDir, const char *to, int flags) noexcept {
  return at_any(fromDir, from, toDir, to,
                [&](int a, const char *x, int b, const char *y) { return ::linkat(a, x, b, y, flags); });
}
inline int link(const char *from, const char *to) noexcept {
  return sys::linkat(AT_FDCWD, from, AT_FDCWD, to, 0);
}
// A link's target is stored as it is, whatever its length; only the link's
// own path is reached.
inline int symlinkat(const char *target, int dir, const char *name) noexcept {
  return at_any(dir, name, [&](int d, const char *n) { return ::symlinkat(target, d, n); });
}
inline int symlink(const char *target, const char *path) noexcept {
  return sys::symlinkat(target, AT_FDCWD, path);
}
inline ssize_t readlinkat(int dir, const char *name, char *buffer, size_t size) noexcept {
  return at_any(dir, name, [&](int d, const char *n) { return ::readlinkat(d, n, buffer, size); });
}
inline ssize_t readlink(const char *path, char *buffer, size_t size) noexcept {
  return sys::readlinkat(AT_FDCWD, path, buffer, size);
}
// A link's target, as stored, of any length: 0, or -1 with errno.
inline int read_link(int dir, const char *name, std::string &target) noexcept {
  try {
    target.assign(256, '\0');
    for (;;) {
      const ssize_t length = sys::readlinkat(dir, name, target.data(), target.size());
      if (length < 0)
        return -1;
      if (static_cast<size_t>(length) < target.size()) {
        target.resize(static_cast<size_t>(length));
        return 0;
      }
      target.resize(target.size() * 2);
    }
  } catch (...) {
    errno = zpf::errno_exception();
    return -1;
  }
}
inline int fchmodat(int dir, const char *name, mode_t mode, int flags) noexcept {
  return at_any(dir, name, [&](int d, const char *n) { return ::fchmodat(d, n, mode, flags); });
}
inline int chmod(const char *path, mode_t mode) noexcept {
  return sys::fchmodat(AT_FDCWD, path, mode, 0);
}
inline int fchownat(int dir, const char *name, uid_t owner, gid_t group, int flags) noexcept {
  return at_any(dir, name, [&](int d, const char *n) { return ::fchownat(d, n, owner, group, flags); });
}
inline int chown(const char *path, uid_t owner, gid_t group) noexcept {
  return sys::fchownat(AT_FDCWD, path, owner, group, 0);
}
inline int lchown(const char *path, uid_t owner, gid_t group) noexcept {
  return sys::fchownat(AT_FDCWD, path, owner, group, AT_SYMLINK_NOFOLLOW);
}
inline int utimensat(int dir, const char *name, const timespec times[2], int flags) noexcept {
  return at_any(dir, name, [&](int d, const char *n) { return ::utimensat(d, n, times, flags); });
}
// utime's times, or now for both when none are given.
inline int utime(const char *path, const struct utimbuf *times) noexcept {
  if (!times)
    return sys::utimensat(AT_FDCWD, path, nullptr, 0);
  const timespec both[2] = {{times->actime, 0}, {times->modtime, 0}};
  return sys::utimensat(AT_FDCWD, path, both, 0);
}
inline int faccessat(int dir, const char *name, int mode, int flags) noexcept {
  return at_any(dir, name, [&](int d, const char *n) { return ::faccessat(d, n, mode, flags); });
}
inline int access(const char *path, int mode) noexcept {
  return sys::faccessat(AT_FDCWD, path, mode, 0);
}
// The calls that have no form relative to a folder take the object opened,
// for its metadata only: macOS's O_EVTONLY reads no data (a placeholder of a
// file kept online is not fetched), and nothing opened waits on a FIFO or
// takes a terminal. A folder that can be searched but not read is taken for
// search only; any other object that cannot be read says so (EACCES), as the
// call on a short path does.
inline int open_object(int dir, const char *name, int flags) noexcept {
#ifdef O_EVTONLY
  const int fd = ::openat(dir, name, O_EVTONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC | flags);
#else
  const int fd = ::openat(dir, name, O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC | flags);
#endif
  if (fd >= 0 || errno != EACCES)
    return fd;
  struct stat st{};
  if (!::fstatat(dir, name, &st, 0) && S_ISDIR(st.st_mode))
    return open_search(dir, name);
  errno = EACCES;
  return -1;
}
// The filesystem a path is on. One that cannot be opened (a file that cannot
// be read) is on its folder's: Linux opens it for its place only (O_PATH).
inline int statvfs(const char *path, struct statvfs *info) noexcept {
  if (whole(path)) {
    const int result = ::statvfs(path, info);
    if (!too_long(result))
      return result;
  }
  const Reach reach(AT_FDCWD, path);
  if (!reach)
    return -1;
#ifdef O_PATH
  const int fd = ::openat(reach.dir(), reach.name(), O_PATH | O_CLOEXEC);
#else
  const int fd = open_object(reach.dir(), reach.name(), 0);
  struct stat st{};
  if (fd < 0 && errno == EACCES && !::fstatat(reach.dir(), reach.name(), &st, 0) && !S_ISDIR(st.st_mode))
    return ::fstatvfs(reach.dir(), info);
#endif
  if (fd < 0)
    return -1;
  const int result = ::fstatvfs(fd, info);
  close_keeping(fd);
  return result;
}
#ifdef __APPLE__
inline ssize_t getxattr(const char *path, const char *name, void *value, size_t size, uint32_t position,
                        int options) noexcept {
  if (whole(path)) {
    const ssize_t result = ::getxattr(path, name, value, size, position, options);
    if (!too_long(result))
      return result;
  }
  const Reach reach(AT_FDCWD, path);
  const int fd =
      reach ? open_object(reach.dir(), reach.name(), options & XATTR_NOFOLLOW ? O_SYMLINK : 0) : -1;
  if (fd < 0)
    return -1;
  const ssize_t result = ::fgetxattr(fd, name, value, size, position, options & ~XATTR_NOFOLLOW);
  close_keeping(fd);
  return result;
}
inline int setxattr(const char *path, const char *name, const void *value, size_t size, uint32_t position,
                    int options) noexcept {
  if (whole(path)) {
    const int result = ::setxattr(path, name, value, size, position, options);
    if (!too_long(result))
      return result;
  }
  const Reach reach(AT_FDCWD, path);
  const int fd =
      reach ? open_object(reach.dir(), reach.name(), options & XATTR_NOFOLLOW ? O_SYMLINK : 0) : -1;
  if (fd < 0)
    return -1;
  const int result = ::fsetxattr(fd, name, value, size, position, options & ~XATTR_NOFOLLOW);
  close_keeping(fd);
  return result;
}
#endif
inline DIR *opendir(const char *path) noexcept {
  if (whole(path)) {
    DIR *dir = ::opendir(path);
    if (dir || errno != ENAMETOOLONG)
      return dir;
  }
  const int fd = at_any(AT_FDCWD, path, [](int d, const char *n) {
    return ::openat(d, n, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  });
  if (fd < 0)
    return nullptr;
  DIR *dir = ::fdopendir(fd);
  if (!dir)
    close_keeping(fd);
  return dir;
}
#ifdef __linux__
// A watch of a long path: its folder opened as a walk opens one, and watched
// through that descriptor's entry in /proc, which leads to the folder
// whatever its path; the watch stays once the descriptor is closed.
inline int inotify_add_watch(int fd, const char *path, uint32_t mask) noexcept {
  if (whole(path)) {
    const int watch = ::inotify_add_watch(fd, path, mask);
    if (!too_long(watch))
      return watch;
  }
  const int folder = at_any(AT_FDCWD, path, [mask](int d, const char *n) {
    return ::openat(d, n, O_PATH | O_CLOEXEC | (mask & IN_DONT_FOLLOW ? O_NOFOLLOW : 0));
  });
  if (folder < 0)
    return -1;
  char entry[32];
  std::snprintf(entry, sizeof entry, "/proc/self/fd/%d", folder);
  const int watch = ::inotify_add_watch(fd, entry, mask & ~IN_DONT_FOLLOW);
  close_keeping(folder);
  return watch;
}
#endif
inline int chdir(const char *path) noexcept {
  if (whole(path)) {
    const int result = ::chdir(path);
    if (!too_long(result))
      return result;
  }
  const int fd = at_any(AT_FDCWD, path, [](int d, const char *n) { return open_search(d, n); });
  if (fd < 0)
    return -1;
  const int result = ::fchdir(fd);
  close_keeping(fd);
  return result;
}

// A path resolved as the system resolves it, one name at a time, where the
// system cannot resolve it whole: a link's target taken in its place (after
// as many links as the system follows, ELOOP; an empty target names
// nothing), ".." the folder above the one reached. 0 with the bytes
// in out, or -1 with errno.
inline int realpath_walk(const char *path, std::string &out) noexcept {
  if (deep(path)) {
    errno = ENAMETOOLONG;
    return -1;
  }
  int dir = -1;
  try {
    std::string done;
    std::vector<std::string> left; // the names still to resolve, the next last
    const auto push = [&left](const std::string &text) {
      size_t end = text.size();
      while (end) {
        size_t start = end;
        while (start && text[start - 1] != '/')
          --start;
        left.push_back(text.substr(start, end - start));
        end = start ? start - 1 : 0;
      }
    };
    if (path[0] != '/') {
      char *here = ::getcwd(nullptr, 0);
      if (!here)
        return -1;
      try {
        done = here;
      } catch (...) {
        std::free(here);
        throw;
      }
      std::free(here);
      if (done == "/")
        done.clear();
    }
    push(path);
    dir = open_search(AT_FDCWD, done.empty() ? "/" : done.c_str());
    if (dir < 0)
      return -1;
    int links = 0;
    while (!left.empty()) {
      const std::string name = left.back();
      left.pop_back();
      if (name.empty() || name == ".")
        continue;
      int next = -1;
      if (name == "..") {
        if (!done.empty())
          done.resize(done.rfind('/'));
        next = open_search(dir, "..");
      } else {
        struct stat st{};
        if (::fstatat(dir, name.c_str(), &st, AT_SYMLINK_NOFOLLOW))
          throw errno;
        if (S_ISLNK(st.st_mode)) {
#ifdef MAXSYMLINKS
          if (++links > MAXSYMLINKS)
#else
          if (++links > 40)
#endif
            throw ELOOP;
          std::string target;
          if (sys::read_link(dir, name.c_str(), target))
            throw errno;
          if (target.empty())
            throw ENOENT;
          // A relative target goes on from the folder that holds the link.
          push(target);
          if (target.empty() || target[0] != '/')
            continue;
          done.clear();
          next = open_search(AT_FDCWD, "/");
        } else {
          done += '/';
          done += name;
          if (left.empty())
            break;
          next = open_search(dir, name.c_str());
        }
      }
      if (next < 0)
        throw errno;
      ::close(dir);
      dir = next;
    }
    ::close(dir);
    dir = -1;
    out = done.empty() ? "/" : done;
    return 0;
  } catch (int error) {
    if (dir >= 0)
      ::close(dir);
    errno = error;
    return -1;
  } catch (...) {
    if (dir >= 0)
      ::close(dir);
    errno = zpf::errno_exception();
    return -1;
  }
}
inline int realpath(const char *path, std::string &out) noexcept {
  if (whole(path)) {
    char *resolved = ::realpath(path, nullptr);
    if (resolved) {
      int result = 0;
      try {
        out = resolved;
      } catch (...) {
        errno = zpf::errno_exception();
        result = -1;
      }
      std::free(resolved);
      return result;
    }
    if (errno != ENAMETOOLONG)
      return -1;
  }
  return sys::realpath_walk(path, out);
}

// A unique name for a folder or file made in a folder at the end of a long
// path, as mkdtemp and mkostemp make one: the X's at the end of pattern
// become letters and digits until make succeeds or fails otherwise.
template <class Make> inline int make_unique(std::string &pattern, Make make) noexcept {
  const size_t xs = pattern.size() - std::min<size_t>(6, pattern.size());
  if (pattern.size() < 6 || pattern.compare(xs, 6, "XXXXXX")) {
    errno = EINVAL;
    return -1;
  }
  static const char kLetters[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  uint64_t seed = static_cast<uint64_t>(::getpid()) * 0x9E3779B97F4A7C15ull ^
                  reinterpret_cast<uintptr_t>(&pattern) ^ static_cast<uint64_t>(::time(nullptr));
  for (int attempt = 0; attempt < 1000; ++attempt) {
    seed = seed * 6364136223846793005ull + 1442695040888963407ull;
    uint64_t bits = seed;
    for (size_t i = 0; i < 6; ++i, bits /= 62)
      pattern[xs + i] = kLetters[bits % 62];
    const Reach reach(AT_FDCWD, pattern.c_str());
    if (!reach)
      return -1;
    const int result = make(reach.dir(), reach.name());
    if (result >= 0 || errno != EEXIST)
      return result;
  }
  errno = EEXIST;
  return -1;
}
// The system's call (whole) on a pattern it takes whole; one it finds too
// long even so (a link on the way makes it so) is made by make_unique, from
// the X's the system may have changed.
template <class Whole, class Make> inline int temp_any(std::string &pattern, Whole call, Make make) noexcept {
  if (whole(pattern.c_str())) {
    const bool xs = pattern.size() >= 6 && !pattern.compare(pattern.size() - 6, 6, "XXXXXX");
    const int result = call(pattern.data());
    if (!xs || !too_long(result))
      return result;
    std::memcpy(&pattern[pattern.size() - 6], "XXXXXX", 6);
  }
  return make_unique(pattern, make);
}
inline int mkdtemp(std::string &pattern) noexcept {
  return temp_any(
      pattern, [](char *p) { return ::mkdtemp(p) ? 0 : -1; },
      [](int d, const char *n) { return ::mkdirat(d, n, 0700); });
}
inline int mkostemp(std::string &pattern, int flags) noexcept {
  return temp_any(
      pattern, [flags](char *p) { return ::mkostemp(p, flags); },
      [flags](int d, const char *n) { return ::openat(d, n, O_RDWR | O_CREAT | O_EXCL | flags, 0600); });
}

} // namespace sys

// For bytes that are the system's already (upstream's FString): no text.
inline int open_native(const char *path, int flags, mode_t mode = 0) noexcept {
  return sys::open(path, flags, mode);
}
inline int stat_native(const char *path, struct stat *st) noexcept {
  return sys::stat(path, st);
}
inline int lstat_native(const char *path, struct stat *st) noexcept {
  return sys::lstat(path, st);
}
inline int unlink_native(const char *path) noexcept {
  return sys::unlink(path);
}
inline int rmdir_native(const char *path) noexcept {
  return sys::rmdir(path);
}

// The system's calls that take a path or a name, for text.
inline int open(const char *path, int flags, mode_t mode = 0) noexcept {
  const Native p(path);
  return p ? sys::open(p.c_str(), flags, mode) : -1;
}
inline int openat(int dir, const char *name, int flags, mode_t mode = 0) noexcept {
  const Native p(name);
  return p ? sys::openat(dir, p.c_str(), flags, mode) : -1;
}
inline int stat(const char *path, struct stat *st) noexcept {
  const Native p(path);
  return p ? sys::stat(p.c_str(), st) : -1;
}
inline int lstat(const char *path, struct stat *st) noexcept {
  const Native p(path);
  return p ? sys::lstat(p.c_str(), st) : -1;
}
inline int fstatat(int dir, const char *name, struct stat *st, int flags) noexcept {
  const Native p(name);
  return p ? sys::fstatat(dir, p.c_str(), st, flags) : -1;
}
// Whether something is at a path: one answer a caller cannot read as a yes or
// no. Absent is ENOENT, or ENOTDIR (a folder on the way is a file, so nothing
// can be there); any other failure (EACCES, EIO, ELOOP, ENAMETOOLONG, and
// ENOMEM, a name's conversion included) is Failed with its error, reported
// as the operation's reason, never taken for absence: out of memory ends the
// operation. New code asks this, not a stat-family call read as a
// bool.
struct Presence {
  enum Kind {
    There,
    Absent,
    Failed
  } kind;
  int error;
};
inline Presence presence_of(int result, int error) noexcept {
  if (!result)
    return {Presence::There, 0};
  return error == ENOENT || error == ENOTDIR ? Presence{Presence::Absent, error}
                                             : Presence{Presence::Failed, error};
}
// The item itself (follow false: a link as a link) or what it leads to.
inline Presence presence(const char *path, bool follow, struct stat *st = nullptr) noexcept {
  struct stat own{};
  const int result = follow ? zpf::os::stat(path, st ? st : &own) : zpf::os::lstat(path, st ? st : &own);
  return presence_of(result, result ? errno : 0);
}
inline Presence presence_at(int dir, const char *name, int flags, struct stat *st = nullptr) noexcept {
  struct stat own{};
  const int result = zpf::os::fstatat(dir, name, st ? st : &own, flags);
  return presence_of(result, result ? errno : 0);
}
#ifdef __linux__
inline int statx(int dir, const char *name, int flags, unsigned mask, struct statx *st) noexcept {
  const Native p(name);
  return p ? sys::statx(dir, p.c_str(), flags, mask, st) : -1;
}
#endif
inline int mkdir(const char *path, mode_t mode) noexcept {
  const Native p(path);
  return p ? sys::mkdir(p.c_str(), mode) : -1;
}
inline int mkdirat(int dir, const char *name, mode_t mode) noexcept {
  const Native p(name);
  return p ? sys::mkdirat(dir, p.c_str(), mode) : -1;
}
inline int rename(const char *from, const char *to) noexcept {
  const Native a(from), b(to);
  return a && b ? sys::rename(a.c_str(), b.c_str()) : -1;
}
inline int renameat(int fromDir, const char *from, int toDir, const char *to) noexcept {
  const Native a(from), b(to);
  return a && b ? sys::renameat(fromDir, a.c_str(), toDir, b.c_str()) : -1;
}
// A rename that never replaces (renameat2's RENAME_NOREPLACE, macOS's
// RENAME_EXCL); a filesystem without one refuses it (rename_exclusive,
// native_io.hpp, does without).
inline int renameat_exclusive(int fromDir, const char *from, int toDir, const char *to) noexcept {
  const Native a(from), b(to);
  return a && b ? sys::renameat_exclusive(fromDir, a.c_str(), toDir, b.c_str()) : -1;
}
inline int unlink(const char *path) noexcept {
  const Native p(path);
  return p ? sys::unlink(p.c_str()) : -1;
}
inline int unlinkat(int dir, const char *name, int flags) noexcept {
  const Native p(name);
  return p ? sys::unlinkat(dir, p.c_str(), flags) : -1;
}
inline int rmdir(const char *path) noexcept {
  const Native p(path);
  return p ? sys::rmdir(p.c_str()) : -1;
}
inline int linkat(int fromDir, const char *from, int toDir, const char *to, int flags) noexcept {
  const Native a(from), b(to);
  return a && b ? sys::linkat(fromDir, a.c_str(), toDir, b.c_str(), flags) : -1;
}
// A link's target is a name too: it is stored as the system's bytes.
inline int symlinkat(const char *target, int dir, const char *name) noexcept {
  const Native a(target), b(name);
  return a && b ? sys::symlinkat(a.c_str(), dir, b.c_str()) : -1;
}
inline int chmod(const char *path, mode_t mode) noexcept {
  const Native p(path);
  return p ? sys::chmod(p.c_str(), mode) : -1;
}
inline int fchmodat(int dir, const char *name, mode_t mode, int flags) noexcept {
  const Native p(name);
  return p ? sys::fchmodat(dir, p.c_str(), mode, flags) : -1;
}
inline int utimensat(int dir, const char *name, const timespec times[2], int flags) noexcept {
  const Native p(name);
  return p ? sys::utimensat(dir, p.c_str(), times, flags) : -1;
}
inline int access(const char *path, int mode) noexcept {
  const Native p(path);
  return p ? sys::access(p.c_str(), mode) : -1;
}
inline int statvfs(const char *path, struct statvfs *info) noexcept {
  const Native p(path);
  return p ? sys::statvfs(p.c_str(), info) : -1;
}
#ifdef __APPLE__
inline ssize_t getxattr(const char *path, const char *name, void *value, size_t size, uint32_t position,
                        int options) noexcept {
  const Native p(path);
  return p ? sys::getxattr(p.c_str(), name, value, size, position, options) : -1;
}
inline int setxattr(const char *path, const char *name, const void *value, size_t size, uint32_t position,
                    int options) noexcept {
  const Native p(path);
  return p ? sys::setxattr(p.c_str(), name, value, size, position, options) : -1;
}
#endif

inline DIR *opendir(const char *path) noexcept {
  const Native p(path);
  return p ? sys::opendir(p.c_str()) : nullptr;
}

// posix_spawn's calls that take a path: each returns an error number. A
// program is handed its words as the system's bytes, a name as the name.
inline int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t *actions, int fd, const char *path,
                                            int flags, mode_t mode) noexcept {
  const Native p(path);
  return p ? ::posix_spawn_file_actions_addopen(actions, fd, p.c_str(), flags, mode) : ENOMEM;
}
inline int posix_spawn_file_actions_addchdir_np(posix_spawn_file_actions_t *actions,
                                                const char *path) noexcept {
  const Native p(path);
  return p ? ::posix_spawn_file_actions_addchdir_np(actions, p.c_str()) : ENOMEM;
}
inline int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *actions,
                       const posix_spawnattr_t *attributes, char *const argv[], char *const env[]) noexcept {
  try {
    const std::string program = native(std::string(path));
    std::vector<std::string> words;
    for (char *const *word = argv; *word; ++word)
      words.push_back(native(std::string(*word)));
    std::vector<char *> args;
    for (auto &word : words)
      args.push_back(word.data());
    args.push_back(nullptr);
    return ::posix_spawn(pid, program.c_str(), actions, attributes, args.data(), env);
  } catch (...) {
    return zpf::errno_exception();
  }
}

// The calls that give a name or a path back: 0 with the text in out, or -1
// with errno.
inline int realpath(const char *path, std::string &out) noexcept {
  const Native p(path);
  if (!p)
    return -1;
  std::string resolved;
  if (sys::realpath(p.c_str(), resolved))
    return -1;
  try {
    out = text(resolved);
    return 0;
  } catch (...) {
    errno = zpf::errno_exception();
    return -1;
  }
}
// A link's target, as stored.
inline int readlinkat(int dir, const char *name, std::string &out) noexcept {
  const Native p(name);
  if (!p)
    return -1;
  try {
    std::string target;
    if (sys::read_link(dir, p.c_str(), target))
      return -1;
    out = text(target);
    return 0;
  } catch (...) {
    errno = zpf::errno_exception();
    return -1;
  }
}
inline int readlink(const char *path, std::string &out) noexcept {
  return readlinkat(AT_FDCWD, path, out);
}
// mkdtemp of pattern, a text ending in XXXXXX, which becomes the folder made.
inline int mkdtemp(std::string &pattern) noexcept {
  if (own_native(pattern.data(), pattern.size()))
    return sys::mkdtemp(pattern); // the X's become letters and digits: still text
  try {
    std::string bytes = native(pattern);
    if (sys::mkdtemp(bytes))
      return -1;
    try {
      pattern = text(bytes);
    } catch (...) {
      sys::rmdir(bytes.c_str());
      throw;
    }
    return 0;
  } catch (...) {
    errno = zpf::errno_exception();
    return -1;
  }
}
// mkostemp of pattern, a text ending in XXXXXX, which becomes the file made:
// its descriptor, or -1.
inline int mkostemp(std::string &pattern, int flags) noexcept {
  if (own_native(pattern.data(), pattern.size()))
    return sys::mkostemp(pattern, flags); // the X's become letters and digits: still text
  try {
    std::string bytes = native(pattern);
    const int fd = sys::mkostemp(bytes, flags);
    if (fd < 0)
      return -1;
    try {
      pattern = text(bytes);
    } catch (...) {
      sys::unlink(bytes.c_str());
      ::close(fd);
      throw;
    }
    return fd;
  } catch (...) {
    errno = zpf::errno_exception();
    return -1;
  }
}
// An environment variable's value as text; false when it is not set.
inline bool getenv(const char *name, std::string &value) {
  const char *set = std::getenv(name);
  if (!set)
    return false;
  value = text(set);
  return true;
}
// The user's entry in the user database, read into entry and buffer; null
// when the user has none. Out of memory is thrown (std::bad_alloc), and a
// lookup that fails otherwise as its read result (system_result.hpp): never
// taken for no entry. An entry too large for the buffer is looked up again in
// one twice as large, up to 1 MiB. "Not found" is 0 with no entry in POSIX,
// but some user databases say it as ENOENT, ESRCH, EBADF or EPERM
// (getpwnam(3), NOTES): those are no entry too.
inline const struct passwd *user_entry(struct passwd &entry, std::vector<char> &buffer) {
  struct passwd *found = nullptr;
  buffer.resize(16384);
  int error;
  while ((error = ::getpwuid_r(::geteuid(), &entry, buffer.data(), buffer.size(), &found)) == ERANGE &&
         buffer.size() < (size_t(1) << 20))
    buffer.resize(buffer.size() * 2);
  if (error == ENOMEM)
    throw std::bad_alloc();
  if (error == ENOENT || error == ESRCH || error == EBADF || error == EPERM)
    return nullptr;
  if (error)
    throw read_result(error);
  return found;
}
// The user's home folder in the user database, as text; empty when the user
// has no entry, or one without an absolute home. A lookup that fails is
// thrown as user_entry throws it: never taken for no home.
inline std::string home_entry() {
  struct passwd entry{};
  std::vector<char> buffer;
  const struct passwd *found = user_entry(entry, buffer);
  if (found && found->pw_dir && found->pw_dir[0] == '/')
    return text(found->pw_dir);
  return {};
}
// Whether an environment variable is set to something (no text needed).
inline bool env_set(const char *name) noexcept {
  const char *set = std::getenv(name);
  return set && *set;
}
// The names in an open folder, "." and ".." left out, each as text, in the
// order read. 0, or errno (names cleared). Out of memory is thrown. The
// strings names holds are written over, keeping their room, so a walk that
// lists folder after folder into one list reads into room it has.
inline int read_names(DIR *stream, std::vector<std::string> &names) {
  size_t n = 0;
  for (;;) {
    errno = 0;
    const dirent *entry = ::readdir(stream);
    if (!entry)
      break;
    if (std::strcmp(entry->d_name, ".") && std::strcmp(entry->d_name, "..")) {
      if (n == names.size())
        names.emplace_back();
      assign_text(entry->d_name, std::strlen(entry->d_name), names[n++]);
    }
  }
  const int error = errno;
  names.resize(error ? 0 : n);
  return error;
}
// The next name in a folder's stream, as text, without "." and "..": 0 with
// the name, 0 with none at its end, or errno. Read one at a time, a folder
// can be left before its end.
inline int read_name(DIR *stream, std::string &name) {
  name.clear();
  for (;;) {
    errno = 0;
    const dirent *entry = ::readdir(stream);
    if (!entry)
      return errno;
    if (std::strcmp(entry->d_name, ".") && std::strcmp(entry->d_name, "..")) {
      assign_text(entry->d_name, std::strlen(entry->d_name), name);
      return 0;
    }
  }
}

// std::filesystem's calls that use the system, for paths that are text. A
// path whose text is its bytes is passed as it is (no copy, so a call that
// allocates nothing still allocates nothing). A filesystem_error names the
// text paths. An error_code overload the standard makes noexcept stays so
// and reports a copy it cannot make as ENOMEM; the others throw
// std::bad_alloc, as the standard's do. A path the system takes only in
// parts (sys::Reach) goes to longfs, which does what the standard says each
// call does through the sys calls, and so does a call the system refuses as
// too long for a short path (longfs::whole_first).
namespace fs = std::filesystem;
inline fs::path native(const fs::path &p) {
  return fs::path(native(p.native()));
}
inline fs::path text(const fs::path &p) {
  return own_text(p.native().data(), p.native().size()) ? p : fs::path(text(p.native()));
}
template <class Call> auto on_native(const fs::path &p, Call call) -> decltype(call(p)) {
  if (own_native(p.native().data(), p.native().size()))
    return call(p);
  return call(native(p));
}
template <class Call>
auto on_native(const fs::path &a, const fs::path &b, Call call) -> decltype(call(a, b)) {
  const bool ownA = own_native(a.native().data(), a.native().size());
  const bool ownB = own_native(b.native().data(), b.native().size());
  if (ownA && ownB)
    return call(a, b);
  return call(ownA ? a : native(a), ownB ? b : native(b));
}
[[noreturn]] inline void rethrow(const fs::filesystem_error &e, const char *what, const fs::path &p1,
                                 const fs::path &p2 = {}) {
  if (p2.empty())
    throw fs::filesystem_error(what, p1, e.code());
  throw fs::filesystem_error(what, p1, p2, e.code());
}
template <class Call> auto with_code(std::error_code &ec, Call call) noexcept -> decltype(call()) {
  using Result = decltype(call());
  try {
    return call();
  } catch (...) {
    ec = std::error_code(zpf::errno_exception(), std::generic_category());
    if constexpr (!std::is_void_v<Result>)
      return Result{};
  }
}

namespace longfs {
// Whether a native path is one the system takes only in parts.
inline bool reached(const fs::path &n) noexcept {
  return !sys::whole(n.c_str());
}
inline std::error_code failed() noexcept {
  return std::error_code(errno, std::generic_category());
}
// The standard's "does not exist": status reports it without an error.
inline bool missing(const std::error_code &ec) noexcept {
  return ec == std::errc::no_such_file_or_directory || ec == std::errc::not_a_directory;
}
inline fs::file_status status_of(int result, const struct stat &st, std::error_code &ec) {
  if (result) {
    ec = failed();
    return fs::file_status(missing(ec) ? fs::file_type::not_found : fs::file_type::none);
  }
  ec.clear();
  const mode_t m = st.st_mode;
  const auto type = S_ISREG(m)    ? fs::file_type::regular
                    : S_ISDIR(m)  ? fs::file_type::directory
                    : S_ISLNK(m)  ? fs::file_type::symlink
                    : S_ISBLK(m)  ? fs::file_type::block
                    : S_ISCHR(m)  ? fs::file_type::character
                    : S_ISFIFO(m) ? fs::file_type::fifo
                    : S_ISSOCK(m) ? fs::file_type::socket
                                  : fs::file_type::unknown;
  return fs::file_status(type, static_cast<fs::perms>(m & 07777));
}
inline fs::file_status status(const fs::path &n, std::error_code &ec) {
  struct stat st{};
  const int result = sys::stat(n.c_str(), &st);
  return status_of(result, st, ec);
}
inline fs::file_status symlink_status(const fs::path &n, std::error_code &ec) {
  struct stat st{};
  const int result = sys::lstat(n.c_str(), &st);
  return status_of(result, st, ec);
}
inline bool exists(const fs::path &n, std::error_code &ec) {
  const auto s = longfs::status(n, ec);
  if (fs::status_known(s))
    ec.clear();
  return fs::exists(s);
}
inline bool is_directory(const fs::path &n, std::error_code &ec) {
  return fs::is_directory(longfs::status(n, ec));
}
inline bool is_regular_file(const fs::path &n, std::error_code &ec) {
  return fs::is_regular_file(longfs::status(n, ec));
}
inline bool is_symlink(const fs::path &n, std::error_code &ec) {
  return fs::is_symlink(longfs::symlink_status(n, ec));
}
inline std::uintmax_t file_size(const fs::path &n, std::error_code &ec) {
  struct stat st{};
  if (sys::stat(n.c_str(), &st))
    ec = failed();
  else if (S_ISDIR(st.st_mode))
    ec = std::make_error_code(std::errc::is_a_directory);
  else if (!S_ISREG(st.st_mode))
    ec = std::make_error_code(std::errc::not_supported);
  else {
    ec.clear();
    return static_cast<std::uintmax_t>(st.st_size);
  }
  return static_cast<std::uintmax_t>(-1);
}
// A name that is not there is no error: nothing was removed.
inline bool remove(const fs::path &n, std::error_code &ec) {
  if (sys::remove(n.c_str())) {
    if (errno == ENOENT)
      ec.clear();
    else
      ec = failed();
    return false;
  }
  ec.clear();
  return true;
}
// A folder already there is no error: none was made.
inline bool create_directory(const fs::path &n, std::error_code &ec) {
  if (!sys::mkdir(n.c_str(), 0777)) {
    ec.clear();
    return true;
  }
  ec = failed();
  struct stat st{};
  if (ec == std::errc::file_exists && !sys::stat(n.c_str(), &st) && S_ISDIR(st.st_mode))
    ec.clear();
  return false;
}
inline bool create_directories(const fs::path &n, std::error_code &ec) {
  const auto s = longfs::status(n, ec);
  if (fs::is_directory(s)) {
    ec.clear();
    return false;
  }
  if (fs::exists(s)) {
    ec = std::make_error_code(std::errc::not_a_directory);
    return false;
  }
  // A status that failed but for absence (a path of more than kMaxNames
  // names, out of memory, an input/output error) fails the call: nothing
  // above is made.
  if (ec && !missing(ec))
    return false;
  const fs::path parent = n.parent_path();
  if (!parent.empty() && parent != n) {
    longfs::create_directories(parent, ec);
    if (ec)
      return false;
  }
  return longfs::create_directory(n, ec);
}
inline fs::path canonical(const fs::path &n, std::error_code &ec) {
  std::string out;
  if (sys::realpath(n.c_str(), out)) {
    ec = failed();
    return {};
  }
  ec.clear();
  return fs::path(out);
}
// The longest leading part that exists, made canonical, and the rest as
// written, made normal.
inline fs::path weakly_canonical(const fs::path &n, std::error_code &ec) {
  std::vector<fs::path> rest;
  fs::path head = n;
  for (;;) {
    struct stat st{};
    if (!sys::stat(head.c_str(), &st))
      break;
    ec = failed();
    if (!missing(ec))
      return {};
    const fs::path up = head.parent_path();
    rest.push_back(head.filename());
    if (up.empty() || up == head) {
      head.clear();
      break;
    }
    head = up;
  }
  fs::path result;
  if (!head.empty()) {
    result = longfs::canonical(head, ec);
    if (ec)
      return {};
  }
  for (auto it = rest.rbegin(); it != rest.rend(); ++it)
    result /= *it;
  ec.clear();
  return result.lexically_normal();
}
inline fs::path read_symlink(const fs::path &n, std::error_code &ec) {
  std::string target;
  if (sys::read_link(AT_FDCWD, n.c_str(), target)) {
    ec = failed();
    return {};
  }
  ec.clear();
  return fs::path(target);
}
inline bool equivalent(const fs::path &a, const fs::path &b, std::error_code &ec) {
  struct stat x{}, y{};
  if (sys::stat(a.c_str(), &x) || sys::stat(b.c_str(), &y)) {
    ec = failed();
    return false;
  }
  ec.clear();
  return x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}
inline void rename(const fs::path &a, const fs::path &b, std::error_code &ec) {
  ec = sys::rename(a.c_str(), b.c_str()) ? failed() : std::error_code();
}
inline void create_symlink(const fs::path &target, const fs::path &link, std::error_code &ec) {
  ec = sys::symlink(target.c_str(), link.c_str()) ? failed() : std::error_code();
}
inline void create_hard_link(const fs::path &target, const fs::path &link, std::error_code &ec) {
  ec = sys::link(target.c_str(), link.c_str()) ? failed() : std::error_code();
}
// The throwing forms: the status calls report a name that is not there in
// what they return, as the standard's do; every other failure is thrown.
template <class Call>
inline auto thrown(const char *what, const fs::path &a, const fs::path &b, bool quiet, Call call) {
  std::error_code ec;
  if constexpr (std::is_void_v<decltype(call(ec))>) {
    call(ec);
    if (ec)
      throw fs::filesystem_error(what, a, b, ec);
  } else {
    auto result = call(ec);
    if (ec && !(quiet && missing(ec)))
      throw fs::filesystem_error(what, a, b, ec);
    return result;
  }
}
// The standard's call (whole) on paths the system takes whole, else longfs's
// (parts); a call the system finds too long even so (a link on the way makes
// it so: macOS takes its target with the rest of the path) is made again by
// longfs, as at_any makes a sys call again. Throwing forms, then forms with
// an error code.
template <class Whole, class Parts>
auto whole_first(bool given, Whole whole, Parts parts) -> decltype(parts()) {
  if (given) {
    try {
      return whole();
    } catch (const fs::filesystem_error &e) {
      if (e.code() != std::errc::filename_too_long)
        throw;
    }
  }
  return parts();
}
template <class Whole, class Parts>
auto whole_first(bool given, std::error_code &ec, Whole whole, Parts parts) -> decltype(parts()) {
  if (given) {
    if constexpr (std::is_void_v<decltype(parts())>) {
      whole();
      if (ec != std::errc::filename_too_long)
        return;
    } else {
      auto result = whole();
      if (ec != std::errc::filename_too_long)
        return result;
    }
  }
  return parts();
}
} // namespace longfs

#define ZPF_OS_FS_THROWING(result, name, quiet)                                                              \
  inline result name(const fs::path &p) {                                                                    \
    try {                                                                                                    \
      return on_native(p, [](const fs::path &n) {                                                            \
        return longfs::whole_first(                                                                          \
            !longfs::reached(n), [&] { return fs::name(n); },                                                \
            [&] {                                                                                            \
              return longfs::thrown(#name, n, {}, quiet,                                                     \
                                    [&](std::error_code &ec) { return longfs::name(n, ec); });               \
            });                                                                                              \
      });                                                                                                    \
    } catch (const fs::filesystem_error &e) {                                                                \
      rethrow(e, #name, p);                                                                                  \
    }                                                                                                        \
  }
#define ZPF_OS_FS_ONE(result, name, quiet)                                                                   \
  ZPF_OS_FS_THROWING(result, name, quiet)                                                                    \
  inline result name(const fs::path &p, std::error_code &ec) noexcept {                                      \
    return with_code(ec, [&] {                                                                               \
      return on_native(p, [&](const fs::path &n) {                                                           \
        return longfs::whole_first(                                                                          \
            !longfs::reached(n), ec, [&] { return fs::name(n, ec); }, [&] { return longfs::name(n, ec); });  \
      });                                                                                                    \
    });                                                                                                      \
  }
ZPF_OS_FS_ONE(fs::file_status, status, true)
ZPF_OS_FS_ONE(fs::file_status, symlink_status, true)
// A yes or no with an error code would take a failure for "no":
// ask presence, or status/symlink_status, whose not_found tells absence apart.
ZPF_OS_FS_THROWING(bool, exists, true)
ZPF_OS_FS_THROWING(bool, is_directory, true)
ZPF_OS_FS_THROWING(bool, is_regular_file, true)
ZPF_OS_FS_THROWING(bool, is_symlink, true)
bool exists(const fs::path &, std::error_code &) = delete;
bool is_directory(const fs::path &, std::error_code &) = delete;
bool is_regular_file(const fs::path &, std::error_code &) = delete;
bool is_symlink(const fs::path &, std::error_code &) = delete;
inline Presence presence(const fs::path &p, bool follow, struct stat *st = nullptr) noexcept {
  return presence(p.c_str(), follow, st);
}
// Out of memory, as the error code of a status read, ends the operation
// (DIVERGENCES.md, "An operation that runs out of memory stops and says so."):
// an item is never left out with it as its reason.
inline void ends_on_out_of_memory(const std::error_code &ec) {
  if (ec == std::errc::not_enough_memory)
    throw std::bad_alloc();
}
ZPF_OS_FS_ONE(std::uintmax_t, file_size, false)
ZPF_OS_FS_ONE(bool, remove, false)
ZPF_OS_FS_ONE(bool, create_directory, false)
ZPF_OS_FS_ONE(bool, create_directories, false)
#undef ZPF_OS_FS_ONE
#undef ZPF_OS_FS_THROWING
// The same names for a status already read, which use nothing of the system.
inline bool exists(fs::file_status s) noexcept {
  return fs::exists(s);
}
inline bool is_directory(fs::file_status s) noexcept {
  return fs::is_directory(s);
}
inline bool is_regular_file(fs::file_status s) noexcept {
  return fs::is_regular_file(s);
}
inline bool is_symlink(fs::file_status s) noexcept {
  return fs::is_symlink(s);
}
#define ZPF_OS_FS_PATH(name)                                                                                 \
  inline fs::path name(const fs::path &p) {                                                                  \
    try {                                                                                                    \
      return text(on_native(p, [](const fs::path &n) {                                                       \
        return longfs::whole_first(                                                                          \
            !longfs::reached(n), [&] { return fs::name(n); },                                                \
            [&] {                                                                                            \
              return longfs::thrown(#name, n, {}, false,                                                     \
                                    [&](std::error_code &ec) { return longfs::name(n, ec); });               \
            });                                                                                              \
      }));                                                                                                   \
    } catch (const fs::filesystem_error &e) {                                                                \
      rethrow(e, #name, p);                                                                                  \
    }                                                                                                        \
  }                                                                                                          \
  inline fs::path name(const fs::path &p, std::error_code &ec) {                                             \
    auto found = on_native(p, [&](const fs::path &n) {                                                       \
      return longfs::whole_first(                                                                            \
          !longfs::reached(n), ec, [&] { return fs::name(n, ec); }, [&] { return longfs::name(n, ec); });    \
    });                                                                                                      \
    return ec ? fs::path() : text(found);                                                                    \
  }
ZPF_OS_FS_PATH(canonical)
ZPF_OS_FS_PATH(weakly_canonical)
ZPF_OS_FS_PATH(read_symlink)
#undef ZPF_OS_FS_PATH
// A call on two paths: the first is reached when it is long, and so is the
// second, except a link's target, which is stored as it is.
#define ZPF_OS_FS_TWO(result, name, both)                                                                    \
  inline result name(const fs::path &a, const fs::path &b) {                                                 \
    try {                                                                                                    \
      return on_native(a, b, [](const fs::path &x, const fs::path &y) {                                      \
        return longfs::whole_first(                                                                          \
            !((both && longfs::reached(x)) || longfs::reached(y)), [&] { return fs::name(x, y); },           \
            [&] {                                                                                            \
              return longfs::thrown(#name, x, y, false,                                                      \
                                    [&](std::error_code &ec) { return longfs::name(x, y, ec); });            \
            });                                                                                              \
      });                                                                                                    \
    } catch (const fs::filesystem_error &e) {                                                                \
      rethrow(e, #name, a, b);                                                                               \
    }                                                                                                        \
  }                                                                                                          \
  inline result name(const fs::path &a, const fs::path &b, std::error_code &ec) noexcept {                   \
    return with_code(ec, [&] {                                                                               \
      return on_native(a, b, [&](const fs::path &x, const fs::path &y) {                                     \
        return longfs::whole_first(                                                                          \
            !((both && longfs::reached(x)) || longfs::reached(y)), ec, [&] { return fs::name(x, y, ec); },   \
            [&] { return longfs::name(x, y, ec); });                                                         \
      });                                                                                                    \
    });                                                                                                      \
  }
ZPF_OS_FS_TWO(bool, equivalent, true)
ZPF_OS_FS_TWO(void, rename, true)
ZPF_OS_FS_TWO(void, create_symlink, false)
ZPF_OS_FS_TWO(void, create_hard_link, true)
#undef ZPF_OS_FS_TWO
// A link's target is the bytes stored in it, whatever they are (APFS keeps
// bytes that are not UTF-8 there too). A copy of a link carries them as they
// are, through these; read_symlink and readlink give a target's text, to show
// or follow it. The link's own path is text.
inline fs::path read_symlink_bytes(const fs::path &link) {
  try {
    return on_native(link, [](const fs::path &n) {
      return longfs::whole_first(
          !longfs::reached(n), [&] { return fs::read_symlink(n); },
          [&] {
            return longfs::thrown("read_symlink", n, {}, false,
                                  [&](std::error_code &ec) { return longfs::read_symlink(n, ec); });
          });
    });
  } catch (const fs::filesystem_error &e) {
    rethrow(e, "read_symlink", link);
  }
}
inline fs::path read_symlink_bytes(const fs::path &link, std::error_code &ec) {
  return on_native(link, [&](const fs::path &n) {
    return longfs::whole_first(
        !longfs::reached(n), ec, [&] { return fs::read_symlink(n, ec); },
        [&] { return longfs::read_symlink(n, ec); });
  });
}
inline void create_symlink_bytes(const fs::path &target, const fs::path &link, std::error_code &ec) noexcept {
  with_code(ec, [&] {
    on_native(link, [&](const fs::path &n) {
      longfs::whole_first(
          !longfs::reached(n), ec, [&] { fs::create_symlink(target, n, ec); },
          [&] { longfs::create_symlink(target, n, ec); });
    });
  });
}
inline int readlinkat_bytes(int dir, const char *name, std::string &target) noexcept {
  const Native p(name);
  return p ? sys::read_link(dir, p.c_str(), target) : -1;
}
inline int symlinkat_bytes(const char *target, int dir, const char *name) noexcept {
  const Native p(name);
  return p ? sys::symlinkat(target, dir, p.c_str()) : -1;
}
inline fs::path temp_directory_path() {
  return text(fs::temp_directory_path());
}
inline fs::path temp_directory_path(std::error_code &ec) {
  auto found = fs::temp_directory_path(ec);
  return ec ? fs::path() : text(found);
}
} // namespace zpf::os
