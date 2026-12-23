// Folder walks that hold a bounded number of descriptors at any depth.
//
// Each folder's names are read in full before the walk goes into it, so no
// directory stream stays open across levels, and a depth-first walk keeps only
// its root and its last few levels open (FolderChain): a folder closed on the
// way down is opened again through ".." on the way back up, and must still be
// the folder that was entered. No std::filesystem iterator is used: libstdc++
// allocates inside noexcept functions there, so running out of memory would
// end the process.
#pragma once
#include "os_edge.hpp"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <deque>
#include <dirent.h>
#include <fcntl.h>
#include <new>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace zpf {

struct WalkFd {
  int fd;
  explicit WalkFd(int f) : fd(f) {}
  WalkFd(const WalkFd &) = delete;
  WalkFd &operator=(const WalkFd &) = delete;
  ~WalkFd() {
    if (fd >= 0)
      ::close(fd);
  }
};

// A folder opened with flags (O_NOFOLLOW to refuse a link). One that can be
// searched but not read, such as a write-only drop folder, is opened for
// search only where the system can: *at calls below it still work.
inline int open_folder(int at, const char *name, int flags) {
  const int fd = os::openat(at, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | flags);
  if (fd >= 0 || errno != EACCES)
    return fd;
#if defined(O_PATH)
  return os::openat(at, name, O_PATH | O_DIRECTORY | O_CLOEXEC | flags);
#elif defined(O_SEARCH)
  const int search = os::openat(at, name, O_SEARCH | O_CLOEXEC | flags);
  if (search < 0 && (errno == EINVAL || errno == ENOTSUP))
    errno = EACCES; // a system without search-only opens says no as before
  return search;
#else
  return fd;
#endif
}

// The names in an open folder, as text, without "." and "..", sorted. 0 or errno,
// with no names. Out of memory is thrown, as everywhere: it ends the
// operation rather than leave a folder out. The strings names holds are
// written over (os::read_names): a walk lists each level into one list kept
// from folder to folder.
inline int list_names(int dir, std::vector<std::string> &names) {
  const int copy = os::openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (copy < 0) {
    const int error = errno;
    names.clear();
    if (error == ENOMEM)
      throw std::bad_alloc();
    return error;
  }
  DIR *stream = ::fdopendir(copy);
  if (!stream) {
    const int error = errno;
    ::close(copy);
    names.clear();
    if (error == ENOMEM)
      throw std::bad_alloc();
    return error;
  }
  struct Stream {
    DIR *dir;
    ~Stream() { ::closedir(dir); }
  } owned{stream};
  if (const int error = os::read_names(stream, names)) {
    if (error == ENOMEM)
      throw std::bad_alloc();
    return error;
  }
  std::sort(names.begin(), names.end());
  return 0;
}

// The same for a folder named by path. A link there is followed only with
// follow.
inline int list_names(const char *path, std::vector<std::string> &names, bool follow = false) {
  WalkFd dir{os::open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | (follow ? 0 : O_NOFOLLOW))};
  if (dir.fd < 0) {
    const int error = errno;
    names.clear();
    if (error == ENOMEM)
      throw std::bad_alloc();
    return error;
  }
  return list_names(dir.fd, names);
}

// The names in an open folder one at a time, as text, without "." and "..",
// in the order the system gives them, so a walk that stops at a limit reads
// no further. Out of memory is thrown, as list_names throws it.
class FolderNames {
public:
  explicit FolderNames(int dir) {
    const int copy = os::openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    stream_ = copy < 0 ? nullptr : ::fdopendir(copy);
    if (stream_)
      return;
    error_ = errno;
    if (copy >= 0)
      ::close(copy);
    if (error_ == ENOMEM)
      throw std::bad_alloc();
  }
  FolderNames(const FolderNames &) = delete;
  FolderNames &operator=(const FolderNames &) = delete;
  ~FolderNames() {
    if (stream_)
      ::closedir(stream_);
  }
  // The next name; false at the end, or once the folder cannot be read.
  bool next(std::string &name) {
    name.clear();
    if (error_)
      return false;
    if ((error_ = os::read_name(stream_, name)) == ENOMEM)
      throw std::bad_alloc();
    return !error_ && !name.empty();
  }

private:
  DIR *stream_ = nullptr;
  int error_ = 0;
};

// The folders of a depth-first walk below a root folder, which stays the
// caller's. The root and at most kOpenLevels folders below it hold
// descriptors; one closed on the way down is opened again through ".." on the
// way back up, and must be the same folder (ESTALE otherwise). After a
// failed leave() the walk cannot go on: lost() says why, and fd() is -1.
class FolderChain {
public:
  static constexpr size_t kOpenLevels = 8;
  explicit FolderChain(int root) : root_(root) {}
  FolderChain(const FolderChain &) = delete;
  FolderChain &operator=(const FolderChain &) = delete;
  ~FolderChain() {
    for (const auto &level : levels_)
      if (level.fd >= 0)
        ::close(level.fd);
  }
  // The deepest folder entered, or the root.
  int fd() const { return levels_.empty() ? root_ : levels_.back().fd; }
  size_t depth() const { return levels_.size(); }
  int lost() const { return lost_; }
  // Opens the folder name in the deepest one, without following a link, as
  // the new deepest. With expected, it must be that object. 0 or errno.
  int enter(const char *name, const struct stat *expected = nullptr) {
    if (lost_)
      return lost_;
    if (levels_.size() == levels_.capacity())
      levels_.reserve(levels_.empty() ? 16 : 2 * levels_.size());
    const int child = os::openat(fd(), name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (child < 0)
      return errno;
    struct stat st{};
    int error = ::fstat(child, &st) ? errno : 0;
    if (!error && expected && (st.st_dev != expected->st_dev || st.st_ino != expected->st_ino))
      error = ESTALE;
    if (error) {
      ::close(child);
      return error;
    }
    levels_.push_back({child, st.st_dev, st.st_ino});
    if (levels_.size() > kOpenLevels) {
      auto &shallow = levels_[levels_.size() - 1 - kOpenLevels];
      if (shallow.fd >= 0) {
        ::close(shallow.fd);
        shallow.fd = -1;
      }
    }
    return 0;
  }
  // Back to the folder above the deepest. 0 or errno.
  int leave() {
    if (lost_)
      return lost_;
    const size_t n = levels_.size();
    if (n >= 2 && levels_[n - 2].fd < 0) {
      auto &parent = levels_[n - 2];
      const int up = os::openat(levels_[n - 1].fd, "..", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
      struct stat st{};
      int error = up < 0 ? errno : ::fstat(up, &st) ? errno : 0;
      if (!error && (st.st_dev != parent.dev || st.st_ino != parent.ino))
        error = ESTALE;
      if (error) {
        if (up >= 0)
          ::close(up);
        lost_ = error;
        ::close(levels_.back().fd);
        levels_.pop_back();
        return error;
      }
      parent.fd = up;
    }
    ::close(levels_.back().fd);
    levels_.pop_back();
    return 0;
  }

private:
  struct Level {
    int fd;
    dev_t dev;
    ino_t ino;
  };
  int root_;
  int lost_ = 0;
  std::vector<Level> levels_;
};

// A folder this user owns gets owner rwx, so it can be listed and emptied
// (archive modes can take them away in a stage). Best effort: opening the
// folder then says why it cannot be.
inline void open_up(int dir, const char *name, const struct stat &st) {
  if ((st.st_mode & 0700) != 0700 && st.st_uid == ::geteuid())
    os::fchmodat(dir, name, (st.st_mode | 0700) & 07777, AT_SYMLINK_NOFOLLOW);
}
// The same for a folder already open, where the call above is not supported
// (a system without AT_SYMLINK_NOFOLLOW for modes) and the folder can be read.
inline void open_up(int fd) {
  struct stat st{};
  if (!::fstat(fd, &st) && (st.st_mode & 0700) != 0700 && st.st_uid == ::geteuid())
    ::fchmod(fd, (st.st_mode | 0700) & 07777);
}

// Whether the folder name in dir (lstat st), whose own folder is on device
// here, is the root of a mount, which a removal never enters, as upstream's
// never enters a reparse point. Linux 5.8 and later marks one (statx), a
// bind mount of the same filesystem too; a btrfs subvolume that is not
// mounted is a folder. Elsewhere, and on an older Linux, a folder on another
// device is one. Out of memory asking (ENOMEM, a converted name's included)
// is thrown, as list_names throws it: never taken for a folder that is no
// mount.
inline bool mount_root(int dir, const char *name, const struct stat &st, dev_t here) {
#if defined(__linux__) && defined(STATX_BASIC_STATS)
#ifndef STATX_ATTR_MOUNT_ROOT
#define STATX_ATTR_MOUNT_ROOT 0x00002000
#endif
  struct statx x{};
  if (os::statx(dir, name, AT_SYMLINK_NOFOLLOW | AT_NO_AUTOMOUNT, 0, &x)) {
    if (errno == ENOMEM)
      throw std::bad_alloc();
  } else if (x.stx_attributes_mask & STATX_ATTR_MOUNT_ROOT)
    return x.stx_attributes & STATX_ATTR_MOUNT_ROOT;
#else
  (void)dir;
  (void)name;
#endif
  return st.st_dev != here;
}

// Removes everything in the deepest folder of chain without following links,
// as upstream's RemoveDirWithSubItems does: past an item that cannot be
// removed it removes the rest, and keeps each folder holding such an item.
// With restore, folders get owner rwx first (open_up). A mount inside the
// folder (mount_root) is never entered and is left, EBUSY, as the system
// refuses to remove a mount point; with device, an item on another device is
// left, EXDEV. 0, or errno of the last item that could not be removed, whose
// path below the folder goes to failed when given. Out of memory (ENOMEM,
// the kernel's or a converted name's) ends the walk instead, thrown as
// list_names throws it: nothing more is removed, and no later failure takes
// its place. Iterative: any depth fits the stack.
// ZPF: upstream forgets a file it cannot delete, and fails with the folder's
// "not empty"; here a file counts as a subfolder does.
inline int remove_inside(FolderChain &chain, bool restore, const dev_t *device = nullptr,
                         std::string *failed = nullptr) {
  struct Frame {
    std::vector<std::string> names;
    size_t next = 0;
    std::string name; // in the folder above
    struct stat pinned{};
    int failed = 0;
  };
  // frames[0..depth] are the folders the walk is in; a deeper frame keeps its
  // room for the next folder at its depth (list_names writes over its
  // names). A deque: a frame added never moves one in use.
  std::deque<Frame> frames(1);
  size_t depth = 0;
  if (::fstat(chain.fd(), &frames[0].pinned))
    return errno;
  if (const int error = list_names(chain.fd(), frames[0].names))
    return error;
  // The item name of the deepest folder could not be removed.
  const auto fail = [&](int error, const std::string &name) {
    if (error == ENOMEM)
      throw std::bad_alloc();
    frames[depth].failed = error;
    if (!failed)
      return;
    failed->clear();
    for (size_t i = 1; i <= depth; ++i)
      *failed += frames[i].name + "/";
    *failed += name;
  };
  for (;;) {
    auto &frame = frames[depth];
    if (frame.next < frame.names.size()) {
      const std::string &name = frame.names[frame.next++];
      struct stat st{};
      if (os::fstatat(chain.fd(), name.c_str(), &st, AT_SYMLINK_NOFOLLOW)) {
        if (errno != ENOENT)
          fail(errno, name);
        continue;
      }
      if (device && st.st_dev != *device) {
        fail(EXDEV, name);
        continue;
      }
      if (S_ISDIR(st.st_mode) && mount_root(chain.fd(), name.c_str(), st, frame.pinned.st_dev)) {
        fail(EBUSY, name);
        continue;
      }
      if (!S_ISDIR(st.st_mode)) {
        if (os::unlinkat(chain.fd(), name.c_str(), 0) && errno != ENOENT)
          fail(errno, name);
        continue;
      }
      if (restore)
        open_up(chain.fd(), name.c_str(), st);
      if (const int error = chain.enter(name.c_str(), &st)) {
        if (error != ENOENT)
          fail(error, name);
        continue;
      }
      if (restore)
        open_up(chain.fd());
      if (depth + 1 == frames.size())
        frames.emplace_back();
      Frame &child = frames[++depth];
      child.next = 0;
      child.name = name;
      child.pinned = st;
      child.failed = list_names(chain.fd(), child.names);
      // A folder that cannot be listed is the item that could not be removed.
      if (failed && child.failed) {
        failed->clear();
        for (size_t i = 1; i <= depth; ++i)
          *failed += (i > 1 ? "/" : "") + frames[i].name;
      }
      continue;
    }
    if (depth == 0)
      return frame.failed;
    const Frame &done = frame;
    --depth;
    if (const int error = chain.leave()) {
      if (failed)
        fail(error, done.name);
      return error;
    }
    auto &parent = frames[depth];
    if (done.failed) {
      parent.failed = done.failed;
      continue;
    }
    // Removed only while it is still the folder that was emptied.
    struct stat now{};
    if (os::fstatat(chain.fd(), done.name.c_str(), &now, AT_SYMLINK_NOFOLLOW)) {
      if (errno != ENOENT)
        fail(errno, done.name);
    } else if (now.st_dev != done.pinned.st_dev || now.st_ino != done.pinned.st_ino) {
      fail(ESTALE, done.name);
    } else if (os::unlinkat(chain.fd(), done.name.c_str(), AT_REMOVEDIR) && errno != ENOENT) {
      fail(errno, done.name);
    }
  }
}

// The removals below are safe in destructors: running out of memory is
// ENOMEM, and nothing is thrown.
// Removes everything in the open folder dir. 0 or errno (remove_inside).
inline int remove_contents(int dir, bool restore, const dev_t *device = nullptr,
                           std::string *failed = nullptr) noexcept {
  try {
    FolderChain chain(dir);
    return remove_inside(chain, restore, device, failed);
  } catch (...) { // std::bad_alloc, the only exception here
    return zpf::errno_exception();
  }
}

// Removes name in the open folder parent and, for a folder, everything in it.
// The folder is removed only while it is the one that was emptied (ESTALE
// otherwise); a mount root is not entered (EBUSY). 0 or errno (remove_inside).
inline int remove_named(int parent, const char *name, bool restore) {
  struct stat st{}, here{};
  if (os::fstatat(parent, name, &st, AT_SYMLINK_NOFOLLOW))
    return errno;
  if (!S_ISDIR(st.st_mode))
    return os::unlinkat(parent, name, 0) ? errno : 0;
  // A mount is never entered (mount_root): its mount point is all there is
  // to remove, which the system refuses.
  if (::fstat(parent, &here))
    return errno;
  if (mount_root(parent, name, st, here.st_dev))
    return EBUSY;
  if (restore)
    open_up(parent, name, st);
  FolderChain chain(parent);
  if (const int error = chain.enter(name, &st))
    return error;
  if (restore)
    open_up(chain.fd());
  const int inside = remove_inside(chain, restore);
  if (const int error = chain.leave())
    return error;
  if (inside)
    return inside;
  struct stat now{};
  if (os::fstatat(parent, name, &now, AT_SYMLINK_NOFOLLOW))
    return errno;
  if (now.st_dev != st.st_dev || now.st_ino != st.st_ino)
    return ESTALE;
  return os::unlinkat(parent, name, AT_REMOVEDIR) ? errno : 0;
}
// remove_named, safe in destructors.
inline int remove_tree(int parent, const char *name, bool restore) noexcept {
  try {
    return remove_named(parent, name, restore);
  } catch (...) { // std::bad_alloc, the only exception here
    return zpf::errno_exception();
  }
}

// The same for the item at an absolute path, by its folder and name.
inline int remove_tree(const char *path, bool restore) noexcept {
  try {
    const std::string whole = path;
    const auto slash = whole.find_last_of('/');
    if (slash == std::string::npos || slash + 1 == whole.size())
      return EINVAL;
    const std::string folder = slash ? whole.substr(0, slash) : "/";
    WalkFd parent{open_folder(AT_FDCWD, folder.c_str(), 0)};
    if (parent.fd < 0)
      return errno;
    return remove_named(parent.fd, whole.c_str() + slash + 1, restore);
  } catch (...) { // std::bad_alloc, the only exception here
    return zpf::errno_exception();
  }
}

// The folder holding a listed item below root (an absolute folder), its
// folders opened one at a time and never through a link, as zpf_mutate_path
// walks them (mutate_zpfm.cpp): a descriptor, the caller's to close, with
// leaf the item's own name. -1 with errno (EINVAL for a name zpf_mutate_path
// refuses). May throw std::bad_alloc.
int listed_item_folder(const char *root, const char *name, std::string &leaf);

} // namespace zpf
