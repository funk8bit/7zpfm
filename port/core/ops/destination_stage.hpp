// One private staging directory on the destination filesystem. Archive data
// is extracted into it once and then published beside it by link or rename,
// so extraction never needs temporary space elsewhere and decrypted data never
// lands in the system temporary directory.
#pragma once
#include "../os/os_edge.hpp"
#include "../../abi/zpfm.h"
#include "../os/folder_walk.hpp"
#include "../os/native_io.hpp"
#include "../os/system_result.hpp"
#include "../../../vendor/7zip/CPP/7zip/Crypto/HmacSha256.h"
#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <random>
#include <signal.h>
#include <string>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <vector>

namespace zpf {

inline constexpr const char *kStagePrefix = ".zpf-stage-";

// What a stage publishes into the destination is named below the stage's
// folder: names, never a path step. Every publication checks each one it is
// given (ExtractWriter, the copy out of an archive), whatever its caller
// computed, so nothing can be published outside the destination; a name
// that fails is the caller's fault.
inline void published_name(const std::string &name) {
  size_t start = 0;
  for (;;) {
    const auto end = name.find('/', start);
    const auto part = name.substr(start, end == std::string::npos ? end : end - start);
    if (part.empty() || part == "." || part == "..")
      throw ZPFM_ERR_INTERNAL;
    if (end == std::string::npos)
      return;
    start = end + 1;
  }
}

// Names of a directory's entries, sorted, without "." and "..".
inline std::vector<std::string> directory_entries(int dir) {
  std::vector<std::string> names;
  if (const int error = list_names(dir, names))
    throw zpf::system_result(ZPFM_ERR_WRITE, error);
  return names;
}

// Bytes an unprivileged writer can still use on a filesystem.
inline uint64_t available_space(const struct statvfs &info) {
  const uint64_t blocks = info.f_bavail;
  const uint64_t size = info.f_frsize ? info.f_frsize : info.f_bsize;
  if (size && blocks > UINT64_MAX / size)
    return UINT64_MAX;
  return blocks * size;
}
// On the filesystem holding dir; unknown is UINT64_MAX, which refuses nothing.
inline uint64_t available_space(int dir) {
  struct statvfs info{};
  return ::fstatvfs(dir, &info) ? UINT64_MAX : available_space(info);
}
// Out of memory asking (ENOMEM, a converted name's included) is thrown: never
// taken for unknown.
inline uint64_t available_space(const std::filesystem::path &dir) {
  struct statvfs info{};
  if (os::statvfs(dir.c_str(), &info)) {
    if (errno == ENOMEM)
      throw std::bad_alloc();
    return UINT64_MAX;
  }
  return available_space(info);
}

// A stage is named for its process and a random number, then a tag: the
// first 8 bytes of HMAC-SHA-256 over those two, keyed by the machine's
// identity, in hex. An archive can give a folder any name, owner and mode an
// extraction makes, but not a tag it cannot compute: stale-stage cleanup
// takes only a tagged folder for a leftover. The key also keeps the cleanup
// from touching stages another machine is using on a shared filesystem.
//
// The machine's identity: macOS's host UUID, or Linux's machine-id, which
// systemd asks to be used only hashed so, keyed by the application. 0 with
// key empty when the machine has none (then no stage is taken for a
// leftover); the errno of a read that ran out of memory or descriptors.
inline int stage_key(std::string &key) {
  key.clear();
#ifdef __APPLE__
  uuid_t id;
  const struct timespec wait = {1, 0};
  if (!::gethostuuid(id, &wait))
    key.assign(reinterpret_cast<const char *>(id), sizeof id);
#else
  for (const char *file : {"/etc/machine-id", "/var/lib/dbus/machine-id"}) {
    std::string text;
    if (!read_whole_file(file, text, 64, O_NONBLOCK)) {
      if (errno == ENOMEM || errno == EMFILE || errno == ENFILE)
        return errno;
      continue;
    }
    if (!text.empty() && text.back() == '\n')
      text.pop_back();
    if (text.size() == 32 && text.find_first_not_of("0123456789abcdef") == std::string::npos) {
      key = text;
      break;
    }
  }
#endif
  return 0;
}
// The name of process pid's stage numbered number (8 hex digits), tagged
// with key; with no key, its tag is random and no cleanup accepts it.
inline std::string stage_name(const std::string &key, long pid, const std::string &number) {
  const std::string named = std::to_string(pid) + "-" + number;
  unsigned char digest[NCrypto::NSha256::kDigestSize];
  if (key.empty()) {
    std::random_device random;
    for (size_t i = 0; i < 8; i += 4) {
      const unsigned value = random();
      std::memcpy(digest + i, &value, 4);
    }
  } else {
    NCrypto::NSha256::CHmac mac;
    mac.SetKey(reinterpret_cast<const Byte *>(key.data()), key.size());
    mac.Update(reinterpret_cast<const Byte *>(named.data()), named.size());
    mac.Final(digest);
  }
  char tag[17];
  for (int i = 0; i < 8; ++i)
    std::snprintf(tag + 2 * i, 3, "%02x", digest[i]);
  return std::string(kStagePrefix) + named + "-" + tag;
}

struct DestinationStage {
  int root;         // destination directory, borrowed
  int fd = -1;      // the stage directory
  std::string name; // entry name inside the destination
  std::filesystem::path path;
  bool removed = false;

  // A stage that cannot be made is a destination that cannot be written:
  // with report, an error event names the destination with the reason.
  DestinationStage(int destination, const std::filesystem::path &destinationPath,
                   const ZpfmUpdateCallbacks *report = nullptr)
      : root(destination) {
    const auto failed = [&](int error) {
      const auto reason = zpf::write_result(error);
      if (report && report->event)
        report->event(report->read.user, ZPFM_UPDATE_ERROR, destinationPath.c_str(), reason);
      return reason;
    };
    std::string key;
    if (const int error = stage_key(key))
      throw failed(error);
    std::random_device random;
    for (int attempt = 0; attempt < 100; ++attempt) {
      char number[16];
      std::snprintf(number, sizeof(number), "%08x", static_cast<unsigned>(random()));
      name = stage_name(key, ::getpid(), number);
      if (!os::mkdirat(root, name.c_str(), 0700))
        break;
      if (errno != EEXIST || attempt == 99)
        throw failed(errno);
    }
    fd = os::openat(root, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) {
      const int error = errno;
      os::unlinkat(root, name.c_str(), AT_REMOVEDIR);
      throw failed(error);
    }
    // The destructor does not run for a constructor that throws: the stage,
    // still empty, goes with its descriptor.
    try {
      path = destinationPath / name;
      // A filesystem that keeps no modes (FAT, exFAT, NTFS) shows this private
      // stage open to all; there a leftover is told by its name, owner and
      // process alone.
      struct stat own{};
      removeStale(key, !::fstat(fd, &own) && !(own.st_mode & 077));
    } catch (...) {
      ::close(fd);
      os::unlinkat(root, name.c_str(), AT_REMOVEDIR);
      throw;
    }
  }
  DestinationStage(const DestinationStage &) = delete;
  DestinationStage &operator=(const DestinationStage &) = delete;
  // An operation that failed has its own reason to report; a stage it could
  // not remove is removed by a later extraction into the folder once this
  // process has ended (removeStale).
  ~DestinationStage() {
    remove();
    ::close(fd);
  }
  // Removes the stage and everything in it. 0, or errno of the last item that
  // could not be removed: the caller names the stage, which may hold
  // extracted (decrypted) data.
  int remove() {
    if (removed)
      return 0;
    int error = remove_contents(fd, true);
    if (!error && os::unlinkat(root, name.c_str(), AT_REMOVEDIR))
      error = errno;
    removed = !error;
    return error;
  }
  void clear() {
    if (const int error = remove_contents(fd, true))
      throw zpf::system_result(ZPFM_ERR_WRITE, error);
  }
  uint64_t available() const { return available_space(fd); }

  // Stages of this machine whose process has exited are leftovers of a
  // crash: a folder is one only when its tag is the one key gives its process
  // and number (stage_name). Only private directories we own are removed;
  // nothing else is touched. Best effort: a destination that can be written
  // but not listed, or a leftover that cannot be removed, does not stop this
  // operation.
  void removeStale(const std::string &key, bool modesKept) {
    if (key.empty())
      return;
    const std::string prefix = kStagePrefix;
    std::vector<std::string> entries;
    if (list_names(root, entries))
      return;
    for (const auto &entry : entries) {
      if (entry.compare(0, prefix.size(), prefix) != 0)
        continue;
      char *end = nullptr;
      const long pid = std::strtol(entry.c_str() + prefix.size(), &end, 10);
      if (pid <= 0 || pid == ::getpid() || !end || *end != '-')
        continue;
      // pid-number-tag: the number's 8 digits, then the tag's 16.
      const std::string rest(end + 1);
      if (rest.size() != 25 || rest[8] != '-' || entry != stage_name(key, pid, rest.substr(0, 8)))
        continue;
      if (!::kill(static_cast<pid_t>(pid), 0) || errno != ESRCH)
        continue;
      struct stat info{};
      if (os::fstatat(root, entry.c_str(), &info, AT_SYMLINK_NOFOLLOW) || !S_ISDIR(info.st_mode) ||
          info.st_uid != ::getuid() || (modesKept && (info.st_mode & 077)))
        continue;
      remove_tree(root, entry.c_str(), true);
    }
  }
};

} // namespace zpf
