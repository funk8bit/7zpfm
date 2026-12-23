#include "../os/os_edge.hpp"
#include "exception_barrier.hpp"
#include "../../abi/zpfm.h"
#include "../os/system_result.hpp"
#include "../os/native_io.hpp"
#include "../os/folder_walk.hpp"
#include "../models/name_rules.hpp"
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <cstdio>
#ifdef __APPLE__
#include <cstdlib>
#endif
#include <cstring>
#include <new>
#include <string>
#include <utility>
namespace {
int64_t error(int e) {
  return e == EEXIST || e == ENOTEMPTY ? ZPFM_ERR_EXISTS
         : e == ENOENT                 ? ZPFM_ERR_NOT_FOUND
                                       : zpf::write_result(e);
}
#ifdef __APPLE__
bool sameInode(const struct stat &a, const struct stat &b) {
  return a.st_dev == b.st_dev && a.st_ino == b.st_ino && (a.st_mode & S_IFMT) == (b.st_mode & S_IFMT);
}
// Only a verified link in a private destination-filesystem directory is
// published. A raced source-path replacement cannot publish another inode.
int stagedHardLink(int dest, const char *target, const char *name, const struct stat &pinned) {
  struct Stage {
    int parent, fd = -1;
    char name[64]{};
    bool created = false;
    ~Stage() {
      const int e = errno;
      if (fd >= 0) {
        zpf::os::unlinkat(fd, "item", 0);
        ::close(fd);
      }
      if (created)
        zpf::os::unlinkat(parent, name, AT_REMOVEDIR);
      errno = e;
    }
  } stage{dest};
  for (int attempt = 0; attempt < 64; ++attempt) {
    std::snprintf(stage.name, sizeof(stage.name), ".zpf-link-%08x%08x", arc4random(), arc4random());
    if (!zpf::os::mkdirat(dest, stage.name, 0700)) {
      stage.created = true;
      break;
    }
    if (errno != EEXIST)
      return -1;
  }
  if (!stage.created) {
    errno = EEXIST;
    return -1;
  }
  stage.fd = zpf::os::openat(dest, stage.name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (stage.fd < 0)
    return -1;
  if (zpf::os::linkat(dest, target, stage.fd, "item", 0))
    return -1;
  struct stat linked{};
  if (zpf::os::fstatat(stage.fd, "item", &linked, AT_SYMLINK_NOFOLLOW))
    return -1;
  if (!sameInode(pinned, linked)) {
    errno = ESTALE;
    return -1;
  }
  return zpf::rename_exclusive(stage.fd, "item", dest, name);
}
#endif
} // namespace
#include "../../abi/mutate/zpfm_mutate_path.h"
#include <random>
#include <vector>
namespace {
// The components of a relative path: no empty, "." or ".." component
// (zpf_name_check). A name the user types has no '\' either; an item that
// exists may (the system allows it). False otherwise.
bool pathParts(const char *path, std::vector<std::string> &parts, bool existing) {
  const std::string text = path ? path : "";
  if (text.empty() ||
      zpf::name_reasons(text.data(), text.size(), ZPF_NAME_PATH | (existing ? 0 : ZPF_NAME_NO_BACKSLASH)))
    return false;
  size_t start = 0;
  for (;;) {
    const auto end = text.find('/', start);
    parts.push_back(text.substr(start, end - start));
    if (end == std::string::npos)
      return true;
    start = end + 1;
  }
}
// Opens the folders parts[0..count) below at, one at a time: the folders of
// a listed item never through a link (follow false), those of a typed name
// through its links, as 7zFM's path-based calls follow them (follow true).
// With make, one that is missing is made first. -1 with errno.
int openBelow(int at, const std::vector<std::string> &parts, size_t count, bool make, bool follow) {
  int fd = ::dup(at);
  if (fd < 0)
    return -1;
  for (size_t i = 0; i < count; ++i) {
    if (make && zpf::os::mkdirat(fd, parts[i].c_str(), 0777) && errno != EEXIST) {
      const int e = errno;
      ::close(fd);
      errno = e;
      return -1;
    }
    const int next = zpf::open_folder(fd, parts[i].c_str(), follow ? 0 : O_NOFOLLOW);
    int e = errno;
    // A link opened without following it says ELOOP on Linux and ENOTDIR
    // with O_DIRECTORY on macOS: ELOOP for a link, ENOTDIR for any other
    // item that is not a folder.
    struct stat st{};
    if (next < 0 && !follow && (e == ELOOP || e == ENOTDIR) &&
        !zpf::os::fstatat(fd, parts[i].c_str(), &st, AT_SYMLINK_NOFOLLOW))
      e = S_ISLNK(st.st_mode) ? ELOOP : ENOTDIR;
    ::close(fd);
    if (next < 0) {
      errno = e;
      return -1;
    }
    fd = next;
  }
  return fd;
}
// A rename in two steps, each never replacing, through a name of the item's
// own in its folder: the item's own other spelling, on a filesystem that
// ignores letter case or normalization, is not another item to keep, and
// Linux's rename(2) between two names of one file changes nothing. When the
// second step fails the item takes its name back. -1 with errno.
int renameThrough(int parent, const char *leaf, int destination, const char *to) {
  std::random_device random;
  for (int attempt = 0; attempt < 64; ++attempt) {
    char step[64];
    std::snprintf(step, sizeof(step), ".zpf-rename-%ld-%08x", static_cast<long>(::getpid()),
                  static_cast<unsigned>(random()));
    if (zpf::rename_exclusive(parent, leaf, parent, step)) {
      if (errno == EEXIST)
        continue;
      return -1;
    }
    if (!zpf::rename_exclusive(parent, step, destination, to))
      return 0;
    const int e = errno;
    // An item that cannot take its name back is listed under the step's
    // name: that failure is the one to say.
    if (zpf::rename_exclusive(parent, step, parent, leaf))
      return -1;
    errno = e;
    return -1;
  }
  errno = EEXIST;
  return -1;
}
} // namespace
int zpf::listed_item_folder(const char *root, const char *name, std::string &leaf) {
  std::vector<std::string> parts;
  if (!root || root[0] != '/' || !pathParts(name, parts, true)) {
    errno = EINVAL;
    return -1;
  }
  zpf::WalkFd top{zpf::os::open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
  if (top.fd < 0)
    return -1;
  const int folder = openBelow(top.fd, parts, parts.size() - 1, false, false);
  // Moved, never copied: nothing allocates while the descriptor is not yet
  // the caller's.
  if (folder >= 0)
    leaf = std::move(parts.back());
  return folder;
}
extern "C" int64_t zpf_mutate_path(const char *root, int64_t operation, const char *name,
                                   const char *new_name, int64_t *system_error) {
  return zpf::entry([&]() -> int64_t {
    int64_t ignored = 0;
    int64_t &failure = system_error ? *system_error : ignored;
    failure = 0;
    if (!root || root[0] != '/' || operation < 0 || operation > 3 ||
        (operation == ZPFM_MUTATE_RENAME) != (new_name != nullptr))
      return ZPFM_ERR_INVALID_ARG;
    std::string path = name ? name : "";
    // Upstream makes "a/b/" as "a/b".
    while (operation == ZPFM_MUTATE_CREATE_FOLDER && path.size() > 1 && path.back() == '/')
      path.pop_back();
    std::vector<std::string> parts, target;
    const bool existing = operation == ZPFM_MUTATE_RENAME || operation == ZPFM_MUTATE_DELETE;
    if (!pathParts(path.c_str(), parts, existing) || (new_name && !pathParts(new_name, target, false)))
      return ZPFM_ERR_INVALID_ARG;
    const auto fail = [&](int e) {
      failure = e;
      return error(e);
    };
    zpf::WalkFd top{zpf::os::open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
    if (top.fd < 0)
      return fail(errno);
    const bool create = operation == ZPFM_MUTATE_CREATE_FOLDER;
    // A listed item's folders are never followed through a link; a typed
    // name's are, as 7zFM follows them.
    zpf::WalkFd parent{openBelow(top.fd, parts, parts.size() - 1, create, !existing)};
    if (parent.fd < 0)
      return fail(errno);
    const char *leaf = parts.back().c_str();
    if (operation == ZPFM_MUTATE_CREATE_FILE) {
      const int out =
          zpf::os::openat(parent.fd, leaf, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0666);
      if (out < 0)
        return fail(errno);
      return ::close(out) == 0 ? ZPFM_OK : fail(errno);
    }
    if (create)
      return zpf::os::mkdirat(parent.fd, leaf, 0777) == 0 ? ZPFM_OK : fail(errno);
    if (operation == ZPFM_MUTATE_DELETE) {
      // Links are removed, never followed; past an item that
      // cannot be removed the rest is.
      const int failed = zpf::remove_tree(parent.fd, leaf, false);
      return failed ? fail(failed) : ZPFM_OK;
    }
    if (target == std::vector<std::string>{parts.back()})
      return ZPFM_OK; // the unchanged name, as upstream's rename to itself
    zpf::WalkFd destination{openBelow(parent.fd, target, target.size() - 1, false, true)};
    if (destination.fd < 0)
      return fail(errno);
    const char *to = target.back().c_str();
    struct stat from{}, taken{};
    if (zpf::os::fstatat(parent.fd, leaf, &from, AT_SYMLINK_NOFOLLOW))
      return fail(errno);
    // A new name that differs only in letter case (or normalization) names the
    // item itself on a filesystem that ignores it: the item is renamed, as
    // upstream's MoveFile does, in two steps that never replace. Another link
    // to the same file stays: the second step finds it, and the item keeps
    // its name.
    const auto there = zpf::os::presence_at(destination.fd, to, AT_SYMLINK_NOFOLLOW, &taken);
    if (there.kind == zpf::os::Presence::Failed)
      return fail(there.error); // not taken for a free name
    if (there.kind == zpf::os::Presence::There && taken.st_dev == from.st_dev && taken.st_ino == from.st_ino)
      return renameThrough(parent.fd, leaf, destination.fd, to) == 0 ? ZPFM_OK : fail(errno);
    return zpf::rename_exclusive(parent.fd, leaf, destination.fd, to) == 0 ? ZPFM_OK : fail(errno);
  });
}

extern "C" int64_t zpf_mutate_move(const char *from, const char *to, int64_t *system_error) {
  return zpf::entry([&]() -> int64_t {
    int64_t ignored = 0;
    int64_t &failure = system_error ? *system_error : ignored;
    failure = 0;
    if (!from || from[0] != '/' || !to || to[0] != '/')
      return ZPFM_ERR_INVALID_ARG;
    if (!zpf::rename_exclusive(AT_FDCWD, from, AT_FDCWD, to))
      return ZPFM_OK;
    failure = errno;
    return error(errno);
  });
}

extern "C" int64_t zpf_mutate_path_folder(const char *root, const char *name, char *out, int64_t capacity,
                                          int64_t *system_error) {
  return zpf::entry([&]() -> int64_t {
    int64_t ignored = 0;
    int64_t &failure = system_error ? *system_error : ignored;
    failure = 0;
    std::vector<std::string> parts;
    if (!root || root[0] != '/' || capacity < 0 || (!out && capacity) || !pathParts(name, parts, true))
      return ZPFM_ERR_INVALID_ARG;
    zpf::WalkFd top{zpf::os::open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
    if (top.fd < 0) {
      failure = errno;
      return zpf::read_result(errno);
    }
    zpf::WalkFd folder{openBelow(top.fd, parts, parts.size() - 1, false, false)};
    if (folder.fd < 0) {
      failure = errno;
      return zpf::read_result(errno);
    }
    std::string path = root;
    for (size_t i = 0; i + 1 < parts.size(); ++i)
      path += (path.back() == '/' ? "" : "/") + parts[i];
    if (capacity > (int64_t)path.size())
      std::memcpy(out, path.c_str(), path.size() + 1);
    return (int64_t)path.size();
  });
}

extern "C" int64_t zpf_mutate_focus(int64_t operation, const char *name, const char *value, int64_t succeeded,
                                    char *out, int64_t capacity) {
  return zpf::entry([&]() -> int64_t {
    if (!value || capacity < 0 || (!out && capacity) || (operation == ZPFM_MUTATE_RENAME && !name) ||
        (operation != ZPFM_MUTATE_RENAME && operation != ZPFM_MUTATE_CREATE_FOLDER &&
         operation != ZPFM_MUTATE_CREATE_FILE))
      return ZPFM_ERR_INVALID_ARG;
    std::string focus;
    if (operation == ZPFM_MUTATE_RENAME) {
      const std::string original = name;
      const auto slash = original.rfind('/');
      focus = !succeeded                   ? original
              : slash == std::string::npos ? value
                                           : original.substr(0, slash + 1) + value;
    } else if (succeeded) {
      const std::string typed = value;
      focus = typed.substr(0, typed.find('/'));
    }
    if (capacity > (int64_t)focus.size())
      std::memcpy(out, focus.c_str(), focus.size() + 1);
    return (int64_t)focus.size();
  });
}

#include "../../abi/link/zpfm_link.h"
namespace {
int64_t linkError(int e) {
  if (e == EXDEV)
    return ZPF_LINK_ERR_CROSS_DEVICE;
  if (e == EACCES || e == EPERM || e == EROFS)
    return ZPF_LINK_ERR_PERMISSION;
  return error(e);
}
struct LinkFd {
  int value;
  ~LinkFd() {
    if (value >= 0)
      close(value);
  }
};
int openLinkFolder(const char *directory) {
#ifdef __APPLE__
  return zpf::os::open(directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
#else
  return zpf::os::open(directory, O_PATH | O_DIRECTORY | O_CLOEXEC);
#endif
}
} // namespace
extern "C" int64_t zpf_link_abi_version(void) {
  return ZPF_LINK_ABI_VERSION;
}
extern "C" int64_t zpf_link_caps(void) {
  return ZPF_LINK_CAP_SYMBOLIC | ZPF_LINK_CAP_HARD;
}
extern "C" int64_t zpf_link_create(const char *directory, const char *name, const char *target,
                                   int64_t kind) {
  if (!directory || directory[0] != '/' || !name || !target || !*target ||
      (kind != ZPF_LINK_SYMBOLIC && kind != ZPF_LINK_HARD))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // Inside the try: the name's check can run out of memory.
    if (zpf::name_reasons(name, std::strlen(name), ZPF_NAME_COMPONENT))
      return ZPFM_ERR_INVALID_ARG;
    LinkFd dest{openLinkFolder(directory)};
    if (dest.value < 0)
      return linkError(errno);
    if (kind == ZPF_LINK_SYMBOLIC)
      return zpf::os::symlinkat(target, dest.value, name) == 0 ? ZPFM_OK : linkError(errno);
#ifdef __APPLE__
    struct stat initial{};
    if (zpf::os::fstatat(dest.value, target, &initial, AT_SYMLINK_NOFOLLOW))
      return linkError(errno);
    if (!S_ISREG(initial.st_mode))
      return ZPFM_ERR_NOT_SUPPORTED;
    // O_EVTONLY pins vnode metadata without opening a raced FIFO for data I/O.
    LinkFd source{zpf::os::openat(dest.value, target, O_EVTONLY | O_NOFOLLOW | O_CLOEXEC)};
    if (source.value < 0)
      return errno == ELOOP ? ZPFM_ERR_NOT_SUPPORTED : linkError(errno);
    struct stat info{};
    if (fstat(source.value, &info))
      return linkError(errno);
    if (!S_ISREG(info.st_mode))
      return ZPFM_ERR_NOT_SUPPORTED;
    if (!sameInode(initial, info))
      return ZPFM_ERR_WRITE;
    return stagedHardLink(dest.value, target, name, info) == 0 ? ZPFM_OK : linkError(errno);
#else
    // O_PATH does not open devices/FIFOs for I/O; O_NOFOLLOW rejects symlink
    // objects via fstat. Pin the inode through publication instead of stat+link
    // on a pathname that could be replaced between the two operations.
    LinkFd source{zpf::os::openat(dest.value, target, O_PATH | O_NOFOLLOW | O_CLOEXEC)};
    if (source.value < 0)
      return linkError(errno);
    struct stat info{};
    if (fstat(source.value, &info) != 0)
      return linkError(errno);
    if (!S_ISREG(info.st_mode))
      return ZPFM_ERR_NOT_SUPPORTED;
    const auto pinned = std::string("/proc/self/fd/") + std::to_string(source.value);
    return zpf::os::linkat(AT_FDCWD, pinned.c_str(), dest.value, name, AT_SYMLINK_FOLLOW) == 0
               ? ZPFM_OK
               : linkError(errno);
#endif
  });
}
extern "C" int64_t zpf_link_retarget(const char *directory, const char *name, const char *target) {
  if (!directory || directory[0] != '/' || !name || !target)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    if (zpf::name_reasons(name, std::strlen(name), ZPF_NAME_COMPONENT))
      return ZPFM_ERR_INVALID_ARG;
    LinkFd dest{openLinkFolder(directory)};
    if (dest.value < 0)
      return linkError(errno);
    struct stat item{};
    if (zpf::os::fstatat(dest.value, name, &item, AT_SYMLINK_NOFOLLOW))
      return linkError(errno);
    if (!S_ISLNK(item.st_mode))
      return ZPFM_ERR_EXISTS;
    if (!*target)
      return zpf::os::unlinkat(dest.value, name, 0) == 0 ? ZPFM_OK : linkError(errno);
    // A target as the Link dialog shows the one the link holds is that one:
    // its bytes are kept (a link may hold bytes that are not UTF-8, on macOS
    // too, which its text does not give back).
    std::string current;
    if (!zpf::os::readlinkat_bytes(dest.value, name, current) && zpf::os::text(current) == target)
      return ZPFM_OK;
    // The new link goes beside the old one and is renamed over it, so the
    // name always holds one of the two.
    std::random_device random;
    for (int attempt = 0; attempt < 64; ++attempt) {
      char step[64];
      std::snprintf(step, sizeof(step), ".zpf-link-%ld-%08x", static_cast<long>(::getpid()),
                    static_cast<unsigned>(random()));
      if (zpf::os::symlinkat(target, dest.value, step)) {
        if (errno == EEXIST)
          continue;
        return linkError(errno);
      }
      int64_t result = ZPFM_OK;
      if (zpf::os::fstatat(dest.value, name, &item, AT_SYMLINK_NOFOLLOW))
        result = linkError(errno);
      else if (!S_ISLNK(item.st_mode))
        result = ZPFM_ERR_EXISTS;
      else if (zpf::os::renameat(dest.value, step, dest.value, name))
        result = linkError(errno);
      if (result != ZPFM_OK)
        zpf::os::unlinkat(dest.value, step, 0);
      return result;
    }
    return ZPFM_ERR_EXISTS;
  });
}
