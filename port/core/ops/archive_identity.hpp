#include "../os/os_edge.hpp"
#include "../os/native_stat.hpp"
// Internal POSIX identity guard. Detect replacements and in-place writes before
// publishing a staged archive. Callers must still serialize their own writers.
#pragma once
#include <string>
#include <sys/stat.h>
#include <memory>
#include <mutex>
#include "read_source_identity.hpp"
#include "../os/system_result.hpp"
struct ZpfArchiveIdentity {
  std::string path;
  struct stat original{};
  // Why the last capture could not examine the file (errno), else 0: ENOMEM,
  // a converted name's included, is out of memory, never a file that is not
  // regular.
  int error = 0;
  bool capture(const std::string &p) { return capture(std::string(p)); }
  // A path made beforehand is taken without throwing: after a commit point.
  bool capture(std::string &&p) noexcept {
    path = std::move(p);
    error = zpf::os::lstat(path.c_str(), &original) ? errno : 0;
    return !error && S_ISREG(original.st_mode);
  }
  // Why capture failed: the reason the file cannot be read, or a change when
  // it is no longer a regular file.
  int64_t captureFailure() const { return error ? zpf::read_result(error) : ZPFM_ERR_CHANGED; }
  // OK while the file is as captured; CHANGED when it is not, or cannot be
  // examined; NO_MEM when memory runs out examining it, never said as a change.
  int64_t check() const noexcept {
    struct stat now{};
    if (path.empty())
      return ZPFM_ERR_CHANGED;
    if (zpf::os::lstat(path.c_str(), &now))
      return errno == ENOMEM ? ZPFM_ERR_NO_MEM : ZPFM_ERR_CHANGED;
    return now.st_dev == original.st_dev && now.st_ino == original.st_ino &&
                   now.st_mode == original.st_mode && now.st_size == original.st_size &&
                   zpf::stat_mtime(now).tv_sec == zpf::stat_mtime(original).tv_sec &&
                   zpf::stat_mtime(now).tv_nsec == zpf::stat_mtime(original).tv_nsec &&
                   zpf::stat_ctime(now).tv_sec == zpf::stat_ctime(original).tv_sec &&
                   zpf::stat_ctime(now).tv_nsec == zpf::stat_ctime(original).tv_nsec
               ? ZPFM_OK
               : ZPFM_ERR_CHANGED;
  }
  bool unchanged() const { return check() == ZPFM_OK; }
};
namespace zpf {
// Clears a copy of a password before it goes, as far as the library lets it.
inline void wipe(std::string &text) {
  volatile char *bytes = text.data();
  for (size_t i = 0; i < text.size(); ++i)
    bytes[i] = 0;
  text.clear();
}
// The passwords an archive level keeps for every later operation on it, as
// upstream's CFolderLink keeps its Password: every copy of the level's
// identity shares one cell, as every panel showing the level does. opened is
// the one its open was given, which answers the level's own reopen (upstream
// keeps the archive open and never asks for it again); items starts as that
// and answers its items' questions, and opening an item that asked for
// another replaces it (PanelItemOpen.cpp). In process memory only, never
// written anywhere; the cell clears its copies when it goes.
struct KeptPassword {
  KeptPassword() = default;
  KeptPassword(const KeptPassword &) = delete;
  KeptPassword &operator=(const KeptPassword &) = delete;
  ~KeptPassword() {
    wipe(openText);
    wipe(itemText);
  }
  // The password the open was given, when one was.
  bool opened() const {
    std::lock_guard<std::mutex> hold(lock);
    return hasOpen;
  }
  bool getOpened(std::string &out) const {
    std::lock_guard<std::mutex> hold(lock);
    if (hasOpen)
      out = openText;
    return hasOpen;
  }
  // The password for the level's items, when one is kept.
  bool get(std::string &out) const {
    std::lock_guard<std::mutex> hold(lock);
    if (hasItems)
      out = itemText;
    return hasItems;
  }
  // The open's answer: it opens the level and answers its items.
  void setOpened(const std::string &value) {
    std::string opened(value), items(value);
    std::lock_guard<std::mutex> hold(lock);
    wipe(openText);
    wipe(itemText);
    openText.swap(opened);
    itemText.swap(items);
    hasOpen = hasItems = true;
  }
  // An opened item's answer: it answers the level's items from now on.
  void set(const std::string &value) {
    std::string copy(value);
    std::lock_guard<std::mutex> hold(lock);
    wipe(itemText);
    itemText.swap(copy);
    hasItems = true;
  }

private:
  mutable std::mutex lock;
  bool hasOpen = false, hasItems = false;
  std::string openText, itemText;
};
} // namespace zpf
// Immutable operation identity: handler syntax never shares a path string.
// Directory is the already validated archive-component suffix (not a host path).
struct ZpfOperationIdentity {
  ZpfReadSourceIdentity source;
  std::string directory;
  std::string format;
  bool flat = false;
  bool tree = false; // flat as Tree view lists it
  // A nested view retains its exact parent/member and privately staged bytes.
  // Cache lifetime is independent of any context/folder; it is never published.
  std::shared_ptr<const ZpfOperationIdentity> parent;
  std::shared_ptr<void> cache;
  std::string member;
  // Whether the parent took a write-back when this nested level was entered
  // (the parent was open then): the level's changes can be put back.
  bool parentWritable = true;
  // Why the view this was captured from takes no write-back
  // (zpf_archive_write_state then, a ZPF_OPERATION_MUTATION_* reason), for the
  // question asked once that view may be gone (zpf_external_writable); 0,
  // WRITABLE, for a view that takes one or could not tell.
  int64_t writebackRefusal = 0;
  // The level's kept passwords (zpf::KeptPassword); null for none.
  std::shared_ptr<zpf::KeptPassword> password;
  // As ZpfReadSourceIdentity::check, for this level and every level above it.
  int64_t check() const noexcept {
    const int64_t own = source.check();
    return own || !parent ? own : parent->check();
  }
};
