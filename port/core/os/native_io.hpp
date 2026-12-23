// Internal POSIX access-time and exclusive-publication policy.
#pragma once
#include "os_edge.hpp"
#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <map>
#include <string>
#include <utility>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/param.h>
#include <sys/mount.h>
#endif
namespace zpf {
// Whether a read may open the item of this mode: anything but a FIFO, a
// device or a socket, which a read could wait on without end or change.
inline bool readable_kind(mode_t mode) {
  return !S_ISFIFO(mode) && !S_ISCHR(mode) && !S_ISBLK(mode) && !S_ISSOCK(mode);
}
// 0 when a read may use the open descriptor fd (readable_kind), else errno:
// ENOTSUP for a FIFO, device or socket.
inline int readable_descriptor(int fd) {
  struct stat st{};
  return ::fstat(fd, &st) ? errno : readable_kind(st.st_mode) ? 0 : ENOTSUP;
}
// Upstream's file opens come here too (CFileBase::OpenBinary, patched): a
// descriptor is never inherited by a program started while it is open. A
// read never waits: a FIFO, device or socket where a file was (one swapped in
// after a scan, a FIFO given as an archive or named in a checksum file) is
// refused, ENOTSUP, before it is opened and again once open.
// ZPF: upstream waits on a FIFO without end (CInFile reads block on it). On Linux another process's lease on the file
// (Samba's kernel oplocks, NFS delegations) refuses the open (EWOULDBLOCK)
// rather than waiting for it to break, as volumes are opened
// (volume_streams.hpp). path is the system's bytes, as upstream's FString:
// port code, which holds text, calls os::open_preserving_atime.
inline int open_preserving_atime(const char *path, int flags, mode_t mode, bool preserve) {
  flags |= O_CLOEXEC;
  const bool reading = (flags & O_ACCMODE) == O_RDONLY;
  if (reading) {
    struct stat st{};
    if (!((flags & O_NOFOLLOW) ? os::lstat_native(path, &st) : os::stat_native(path, &st)) &&
        !readable_kind(st.st_mode)) {
      errno = ENOTSUP;
      return -1;
    }
  }
#ifdef __linux__
  if (preserve)
    flags |= O_NOATIME;
#endif
  const int fd = os::open_native(path, reading ? flags | O_NONBLOCK | O_NOCTTY : flags, mode);
  if (fd < 0)
    return fd;
  if (reading) {
    int error = readable_descriptor(fd);
    if (!error && !(flags & O_NONBLOCK)) {
      const int status = ::fcntl(fd, F_GETFL);
      if (status < 0 || ::fcntl(fd, F_SETFL, status & ~O_NONBLOCK))
        error = errno;
    }
    if (error) {
      ::close(fd);
      errno = error;
      return -1;
    }
  }
  if (!preserve)
    return fd;
#ifdef __APPLE__
  // Check the opened object, never a path's parent or an assumed APFS default.
  // F_NOCACHE affects caching, not atime. Never repair atime with futimens:
  // that changes ctime and can conceal changes from source verification.
  struct statfs mount{};
  const int result = ::fstatfs(fd, &mount);
  if (result || !(mount.f_flags & MNT_NOATIME)) {
    const int error = result ? errno : ENOTSUP;
    ::close(fd);
    errno = error;
    return -1;
  }
#elif !defined(__linux__)
  ::close(fd);
  errno = ENOTSUP;
  return -1;
#endif
  return fd;
}
namespace os {
inline int open_preserving_atime(const char *path, int flags, mode_t mode, bool preserve) noexcept {
  const Native p(path);
  return p ? zpf::open_preserving_atime(p.c_str(), flags, mode, preserve) : -1;
}
} // namespace os
// Reads an open file whole from where it is, up to limit bytes. False, with
// errno, when it cannot be read or holds more than limit bytes (EFBIG).
inline bool read_whole_fd(int fd, std::string &out, size_t limit) {
  out.clear();
  char buffer[4096];
  for (;;) {
    const ssize_t n = ::read(fd, buffer, sizeof(buffer));
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      return n == 0;
    if ((size_t)n > limit - out.size()) {
      errno = EFBIG;
      return false;
    }
    out.append(buffer, (size_t)n);
  }
}
// Reads a file whole, up to limit bytes, through a descriptor that is
// close-on-exec, which a C++ stream's is not. False, with errno, when it
// cannot be opened or read, or holds more than limit bytes (EFBIG).
inline bool read_whole_file(const char *path, std::string &out, size_t limit, int flags = 0) {
  struct File {
    int fd;
    ~File() {
      if (fd >= 0)
        ::close(fd);
    }
  } file{os::open(path, O_RDONLY | O_CLOEXEC | flags)};
  if (file.fd < 0)
    return false;
  return read_whole_fd(file.fd, out, limit);
}
// The mount an open file is on: a name can be linked or renamed only within
// one. Linux compares mount IDs, as a bind mount of the same filesystem has
// the same device but refuses both (EXDEV), and devices too, as a btrfs
// subvolume has its own device within one mount and refuses both as well.
// False when it cannot be told.
using MountKey = std::pair<uint64_t, uint64_t>;
inline bool mount_of(int fd, MountKey &mount) {
  struct stat st{};
  if (::fstat(fd, &st))
    return false;
#if defined(__linux__) && defined(STATX_MNT_ID)
  struct statx x{};
  if (os::statx(fd, "", AT_EMPTY_PATH, STATX_MNT_ID, &x) || !(x.stx_mask & STATX_MNT_ID))
    return false;
  mount = {x.stx_mnt_id, static_cast<uint64_t>(st.st_dev)};
  return true;
#elif defined(__linux__)
  return false;
#else
  mount = {static_cast<uint64_t>(st.st_dev), 0};
  return true;
#endif
}
// Filesystems written by an extraction or transfer, flushed once each when the
// operation completes. No file is synced individually.
class FilesystemSync {
public:
  FilesystemSync() = default;
  FilesystemSync(const FilesystemSync &) = delete;
  FilesystemSync &operator=(const FilesystemSync &) = delete;
  ~FilesystemSync() {
    for (const auto &entry : pending)
      ::close(entry.second);
  }
  // Records the filesystem holding fd. False when it cannot be recorded.
  bool note(int fd) {
    struct stat st{};
    if (::fstat(fd, &st))
      return false;
    if (pending.count(st.st_dev))
      return true;
    // The entry is made first, so a copy is never left open by a failure to
    // record it.
    const auto entry = pending.emplace(st.st_dev, -1).first;
    const int copy = ::fcntl(fd, F_DUPFD_CLOEXEC, 0);
    if (copy < 0) {
      const int error = errno;
      pending.erase(entry);
      errno = error;
      return false;
    }
    entry->second = copy;
    return true;
  }
  // Waits until each recorded filesystem has written its data. False on any
  // error, with errno set to the first one.
  bool flush() {
    int error = 0;
    for (const auto &entry : pending) {
#ifdef __APPLE__
      // An error number is returned, or -1 with errno.
      const int result = ::fsync_volume_np(entry.second, SYNC_VOLUME_WAIT);
      const int failed = result == -1 ? errno : result;
#else
      const int failed = ::syncfs(entry.second) ? errno : 0;
#endif
      if (failed && !error)
        error = failed;
      ::close(entry.second);
    }
    pending.clear();
    errno = error;
    return !error;
  }

private:
  std::map<dev_t, int> pending;
};
// A rename that never replaces, as upstream's MoveFile without
// REPLACE_EXISTING. Filesystems without an exclusive rename (exFAT on macOS,
// NFS or FUSE without renameat2 on Linux) refuse it with EINVAL, ENOTSUP or
// ENOSYS. A file is then linked to its new name and unlinked from the old one,
// which cannot replace either. A folder, or a file where hard links are not
// supported either, is renamed once the new name is found free: another
// process could take the name in between, and that is the only race.
inline int rename_exclusive(int from, const char *source, int to, const char *dest) {
  if (!os::renameat_exclusive(from, source, to, dest))
    return 0;
  if (errno != EINVAL && errno != ENOTSUP && errno != EOPNOTSUPP && errno != ENOSYS)
    return -1;
  struct stat item{};
  if (os::fstatat(from, source, &item, AT_SYMLINK_NOFOLLOW))
    return -1;
  if (!S_ISDIR(item.st_mode)) {
    if (!os::linkat(from, source, to, dest, 0)) {
      if (!os::unlinkat(from, source, 0))
        return 0;
      const int error = errno;
      os::unlinkat(to, dest, 0);
      errno = error;
      return -1;
    }
    if (errno == EEXIST)
      return -1;
  }
  struct stat taken{};
  if (!os::fstatat(to, dest, &taken, AT_SYMLINK_NOFOLLOW)) {
    errno = EEXIST;
    return -1;
  }
  if (errno != ENOENT)
    return -1;
  return os::renameat(from, source, to, dest);
}
} // namespace zpf
