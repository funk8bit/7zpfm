// macOS download quarantine (com.apple.quarantine). Output that 7zpfm
// extracts, stages or copies keeps its source's value, so Gatekeeper still
// assesses it. Other platforms have no equivalent: these helpers do nothing.
#pragma once
#include "os_edge.hpp"
#include "../models/text.hpp"
#include <cerrno>
#include <cstdio>
#include <string>
#include <sys/types.h>
#ifdef __APPLE__
#include <sys/xattr.h>
#endif

namespace zpf {

// Where new output takes its value from: one archive-wide value, or each
// filesystem source item's own value.
struct Quarantine {
  bool fromArchive = false;
  std::string value; // archive value, already prepared for its contents
};

#ifdef __APPLE__
inline constexpr const char *kQuarantineAttribute = "com.apple.quarantine";

// A value is "flags;time;agent;uuid", far below this; as Swift's mail reader,
// one read takes at most this much.
inline constexpr size_t kQuarantineLimit = 4096;

inline bool quarantine_value(ssize_t got, const char *data, std::string &value) {
  if (got >= 0) {
    value.assign(data, static_cast<size_t>(got));
    return true;
  }
  value.clear();
  return errno == ENOATTR || errno == ENOTSUP;
}

// The value, empty when there is none (or the filesystem holds none): true.
// A value that cannot be read, a longer one (ERANGE) included, is false with
// errno set: output made without it would escape Gatekeeper, so a source
// whose value cannot be read fails (DIVERGENCES.md, "macOS quarantine.").
inline bool quarantine_read_fd(int fd, std::string &value) {
  char data[kQuarantineLimit];
  const ssize_t got = ::fgetxattr(fd, kQuarantineAttribute, data, sizeof(data), 0, 0);
  return quarantine_value(got, data, value);
}

inline bool quarantine_read_path(const char *path, std::string &value) {
  char data[kQuarantineLimit];
  const ssize_t got = os::getxattr(path, kQuarantineAttribute, data, sizeof(data), 0, XATTR_NOFOLLOW);
  return quarantine_value(got, data, value);
}

// The value is "flags;time;agent;uuid" with hexadecimal flags. Gatekeeper
// approval recorded for the archive (0x0020 assessment passed, 0x0040 user
// approved) does not apply to the new files made from it.
inline std::string quarantine_for_contents(const std::string &value) {
  const auto end = value.find(';');
  if (end == std::string::npos || end == 0 || end > 8)
    return value;
  unsigned long flags = 0;
  for (size_t i = 0; i < end; ++i) {
    const char c = value[i];
    unsigned digit = 0;
    if (c >= '0' && c <= '9')
      digit = static_cast<unsigned>(c - '0');
    else if (c >= 'a' && c <= 'f')
      digit = static_cast<unsigned>(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F')
      digit = static_cast<unsigned>(c - 'A' + 10);
    else
      return value;
    flags = flags * 16 + digit;
  }
  flags &= ~0x0060UL;
  char text[16];
  std::snprintf(text, sizeof(text), "%0*lx", static_cast<int>(end), flags);
  return text + value.substr(end);
}

// Succeeds when the value is recorded, or when the filesystem cannot hold
// extended attributes at all.
inline bool quarantine_write_fd(int fd, const std::string &value) {
  if (value.empty())
    return true;
  if (!::fsetxattr(fd, kQuarantineAttribute, value.data(), value.size(), 0, 0))
    return true;
  return errno == ENOTSUP;
}

inline bool quarantine_write_path(const char *path, const std::string &value) {
  if (value.empty())
    return true;
  if (!os::setxattr(path, kQuarantineAttribute, value.data(), value.size(), 0, XATTR_NOFOLLOW))
    return true;
  return errno == ENOTSUP;
}
#else
inline bool quarantine_read_fd(int, std::string &value) {
  value.clear();
  return true;
}
inline bool quarantine_read_path(const char *, std::string &value) {
  value.clear();
  return true;
}
inline std::string quarantine_for_contents(const std::string &value) {
  return value;
}
inline bool quarantine_write_fd(int, const std::string &) {
  return true;
}
inline bool quarantine_write_path(const char *, const std::string &) {
  return true;
}
#endif

// The archive's value for its contents. A path that is not a regular file is
// a filesystem source, whose items keep their own values. False with errno
// when the archive's value cannot be read.
inline bool quarantine_of_archive(const std::string &path, bool regularFile, Quarantine &result) {
  result = Quarantine{};
  if (!regularFile)
    return true;
  result.fromArchive = true;
  std::string value;
  if (!quarantine_read_path(path.c_str(), value))
    return false;
  result.value = quarantine_for_contents(value);
  return true;
}

// Value for one new item copied from an open source descriptor; false with
// errno when it cannot be read.
inline bool quarantine_for_fd(const Quarantine &policy, int source, std::string &value) {
  if (policy.fromArchive) {
    value = policy.value;
    return true;
  }
  return quarantine_read_fd(source, value);
}

// Value for one new item copied from a source path (directories).
inline bool quarantine_for_path(const Quarantine &policy, const char *source, std::string &value) {
  if (policy.fromArchive) {
    value = policy.value;
    return true;
  }
  return quarantine_read_path(source, value);
}

// What a source whose value cannot be read says, as a write failure is said.
inline const char *const kQuarantineUnreadable =
    ZPF_TEXT("Cannot read the quarantine information of the file");
inline std::string quarantine_failure_text(int error, const std::string &path) {
  return user_text()(kQuarantineUnreadable) + " : " + user_error(error) + " : " + path;
}

} // namespace zpf
