/*
 * The Linux frontends' own calls to the operating system with a name, on
 * standard strings; each frontend converts to its own strings (Qt's in
 * backends/qt/os_names.h). The core's text is UTF-8; a byte of a Linux name
 * that is not UTF-8 is an escape character in it (zpfm_text.h,
 * core/os/os_edge.hpp), so a text round-trips every name. A toolkit's file
 * classes take a name's UTF-8 as its bytes and give U+FFFD for bytes that are
 * not UTF-8: where a frontend itself hands a path to the system, or takes one
 * from it, the name goes through here. os_edge_check fails on such a call
 * elsewhere in a frontend unless it is reviewed there. The calls here reach a
 * path of any length through the core's edge (os_edge.hpp, zpf::os::sys), as
 * the core's do.
 */
#ifndef ZPF_LINUX_OS_NAMES_H
#define ZPF_LINUX_OS_NAMES_H

#include "../../abi/text/zpfm_text.h"
#include "../../core/os/os_edge.hpp"
#include "core_text.h"
#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

// The system's bytes of a text: a path a frontend opens, watches or checks
// itself.
inline std::string zpfNative(const char *text) {
  return zpfSizedString([&](char *out, int64_t capacity) { return zpf_os_native(text, out, capacity); });
}
// The text, as UTF-8, of the system's bytes: the command line, the
// environment, the working folder, a name a watch reports.
inline std::string zpfTextBytes(const char *native) {
  return zpfSizedString([&](char *out, int64_t capacity) { return zpf_os_text(native, out, capacity); });
}
// An environment variable's value as text; empty when it is not set.
inline std::string zpfEnvironmentBytes(const char *name) {
  const char *value = ::getenv(name);
  return value ? zpfTextBytes(value) : std::string();
}
// The working folder as text; empty when it cannot be read.
inline std::string zpfWorkingFolderBytes() {
  std::string folder(PATH_MAX, '\0');
  while (!::getcwd(&folder[0], folder.size())) {
    if (errno != ERANGE)
      return {};
    folder.resize(folder.size() * 2);
  }
  folder.resize(std::strlen(folder.c_str()));
  return zpfTextBytes(folder.c_str());
}
// The running executable's path as text (Linux: /proc/self/exe); empty when
// it cannot be read.
inline std::string zpfExecutableBytes() {
  std::string target(PATH_MAX, '\0');
  for (;;) {
    const ssize_t length = ::readlink("/proc/self/exe", &target[0], target.size());
    if (length < 0)
      return {};
    if (size_t(length) < target.size()) {
      target.resize(size_t(length));
      return zpfTextBytes(target.c_str());
    }
    target.resize(target.size() * 2);
  }
}
// stat (lstat without follow) of a text path: 0, or -1 with errno.
inline int zpfStat(const char *path, struct stat &st, bool follow = true) {
  const std::string native = zpfNative(path);
  return follow ? zpf::os::sys::stat(native.c_str(), &st) : zpf::os::sys::lstat(native.c_str(), &st);
}
inline int zpfStatvfs(const char *path, struct statvfs &info) {
  return zpf::os::sys::statvfs(zpfNative(path).c_str(), &info);
}
// A descriptor for reading a text path (close-on-exec), or -1 with errno.
inline int zpfOpenRead(const char *path, int flags = 0) {
  return zpf::os::sys::open(zpfNative(path).c_str(), O_RDONLY | O_CLOEXEC | flags);
}
inline int zpfInotifyAddWatch(int fd, const char *path, uint32_t mask) {
  return zpf::os::sys::inotify_add_watch(fd, zpfNative(path).c_str(), mask);
}

#endif
