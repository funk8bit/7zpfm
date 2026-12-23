// The freedesktop Trash on Linux (port/abi/linux/zpfm_linux_trash.h).
#include "os_edge.hpp"
#include "../../abi/linux/zpfm_linux_trash.h"
#include "../../abi/scratch/zpfm_scratch.h"
#include "folder_walk.hpp"
#include "linux_paths.hpp"
#include "native_io.hpp"
#include "system_result.hpp"
#include "../models/text.hpp"
#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <pwd.h>
#include <random>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {
// A failure: what failed, then the system's reason.
struct Failure {
  int64_t result;
  std::string text;
};
Failure failed(const zpf::Text &t, const char *what, int error, const char *argument = nullptr) {
  return {zpf::system_result(ZPFM_ERR_WRITE, error), t(what, argument) + ": " + zpf::error_text(error, t)};
}
// A folder the Trash keeps: made (0700) when missing, never followed, owned
// by the user and not writable by group or others. -1 with errno.
int privateFolder(int parent, const char *name) {
  if (zpf::os::mkdirat(parent, name, 0700) < 0 && errno != EEXIST)
    return -1;
  const int fd = zpf::open_folder(parent, name, O_NOFOLLOW);
  struct stat st{};
  if (fd < 0) {
    // A link opened without following it says ENOTDIR with O_DIRECTORY:
    // ELOOP for a link, as zpf_mutate_path says it.
    int e = errno;
    if ((e == ENOTDIR || e == ELOOP) && !zpf::os::fstatat(parent, name, &st, AT_SYMLINK_NOFOLLOW))
      e = S_ISLNK(st.st_mode) ? ELOOP : ENOTDIR;
    errno = e;
    return -1;
  }
  if (::fstat(fd, &st) < 0) {
    const int e = errno;
    ::close(fd);
    errno = e;
    return -1;
  }
  if (st.st_uid != ::geteuid() || (st.st_mode & 0022)) {
    ::close(fd);
    errno = EACCES;
    return -1;
  }
  return fd;
}
// The path a descriptor's folder has, as the kernel knows it.
std::string physical(int fd) {
  char link[64];
  std::snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
  std::string path;
  return !zpf::os::readlink(link, path) && !path.empty() && path[0] == '/' ? path : std::string();
}
// A mount point in /proc/self/mountinfo, its escapes (\040 and the like)
// decoded.
std::string unescape(const std::string &field) {
  std::string out;
  for (size_t i = 0; i < field.size(); ++i)
    if (field[i] == '\\' && i + 3 < field.size() && field[i + 1] >= '0' && field[i + 1] <= '3' &&
        field[i + 2] >= '0' && field[i + 2] <= '7' && field[i + 3] >= '0' && field[i + 3] <= '7') {
      out += char((field[i + 1] - '0') * 64 + (field[i + 2] - '0') * 8 + (field[i + 3] - '0'));
      i += 3;
    } else
      out += field[i];
  return out;
}
// The mount point over path: the longest one that holds it, as QStorageInfo
// takes it. Empty when it cannot be told.
std::string mountPoint(const std::string &path) {
  std::string table, best;
  if (!zpf::read_whole_file("/proc/self/mountinfo", table, 16u << 20))
    return best;
  size_t at = 0;
  while (at < table.size()) {
    size_t end = table.find('\n', at);
    if (end == std::string::npos)
      end = table.size();
    // id parent major:minor root mount-point ...
    size_t field = at;
    for (int skip = 0; skip < 4 && field < end; ++skip) {
      field = table.find(' ', field);
      if (field == std::string::npos || field >= end)
        break;
      ++field;
    }
    const size_t stop = table.find(' ', field);
    if (field < end && stop != std::string::npos && stop <= end) {
      // The table holds the system's bytes: a path is text (os_edge.hpp).
      const std::string point = zpf::os::text(unescape(table.substr(field, stop - field)));
      const bool holds =
          point == "/" || path == point ||
          (path.size() > point.size() && !path.compare(0, point.size(), point) && path[point.size()] == '/');
      if (holds && point.size() >= best.size())
        best = point;
    }
    at = end + 1;
  }
  return best;
}
// A mount point's folder, its path (the kernel's, from mountinfo) walked from
// "/" one part at a time without following links. -1 with errno.
int mountFolder(const std::string &top) {
  zpf::WalkFd fd{zpf::os::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
  for (size_t at = 1; fd.fd >= 0 && at < top.size();) {
    const size_t end = std::min(top.find('/', at), top.size());
    if (end > at) {
      const std::string part = top.substr(at, end - at);
      const int next = zpf::open_folder(fd.fd, part.c_str(), O_NOFOLLOW);
      const int e = errno;
      ::close(fd.fd);
      fd.fd = next;
      errno = e;
    }
    at = end + 1;
  }
  const int out = fd.fd;
  fd.fd = -1;
  return out;
}
bool under(const std::string &path, const std::string &folder) {
  return path.size() > folder.size() && !path.compare(0, folder.size(), folder) && path[folder.size()] == '/';
}
// The specification's Path=: every byte of the name but the unreserved and
// '/' escaped; path is text (os_edge.hpp).
std::string percent(const std::string &path) {
  static const char hex[] = "0123456789ABCDEF";
  std::string out;
  for (const unsigned char c : zpf::os::native(path))
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
        c == '_' || c == '~' || c == '/')
      out += char(c);
    else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  return out;
}
std::string deletionDate() {
  const std::time_t now = std::time(nullptr);
  struct tm local{};
  char text[32] = {};
  if (::localtime_r(&now, &local))
    std::strftime(text, sizeof text, "%Y-%m-%dT%H:%M:%S", &local);
  return text;
}
bool writeAll(int fd, const std::string &data) {
  size_t offset = 0;
  while (offset < data.size()) {
    const ssize_t n = ::write(fd, data.data() + offset, data.size() - offset);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0) {
      if (n == 0)
        errno = EIO;
      return false;
    }
    offset += size_t(n);
  }
  return true;
}
std::string randomName() {
  static const char hex[] = "0123456789abcdef";
  std::random_device random;
  std::string name = "zpfm-";
  for (int i = 0; i < 32; ++i)
    name += hex[random() & 15];
  return name;
}

Failure move(const char *root, const char *item, const zpf::Text &t) {
  std::string leaf;
  zpf::WalkFd parent{zpf::listed_item_folder(root, item, leaf)};
  if (parent.fd < 0) {
    // As a permanent delete says it (zpf_mutate_failure_text).
    const int e = errno;
    return {zpf::system_result(ZPFM_ERR_READ, e),
            e == ELOOP ? t(ZPF_TEXT("The folder is a symbolic link")) : zpf::error_text(e, t)};
  }
  struct stat source{};
  if (zpf::os::fstatat(parent.fd, leaf.c_str(), &source, AT_SYMLINK_NOFOLLOW) < 0)
    return failed(t, ZPF_TEXT("Cannot inspect Trash source"), errno);
  // The item as the user knows it, and as the kernel finds it: its folder
  // resolved, the item itself never followed.
  std::string original = root;
  if (original.size() > 1 && original.back() == '/')
    original.pop_back();
  original += (original == "/" ? "" : "/") + std::string(item);
  const std::string folder = physical(parent.fd);
  const std::string real = folder.empty() ? original : (folder == "/" ? "" : folder) + "/" + leaf;
  // The data folder may be reached through links (a symlinked /home), the
  // user's own configuration, as the scratch store's base is.
  const std::string data = zpf::data_home();
  if (data.empty())
    return failed(t, ZPF_TEXT("Cannot open home Trash location"), ENOENT);
  // The message is written once: room for a path and its reason (64 KiB, as
  // the frontends give); a failure without words is said in the result's.
  char resolved[PATH_MAX + 1] = {};
  std::string message(65536, '\0');
  int homeFd = -1;
  const auto opened = zpf_scratch_base_open(data.c_str(), 1, &homeFd, resolved, sizeof resolved, t.lookup,
                                            t.user, &message[0], int64_t(message.size()));
  if (opened != ZPFM_OK)
    return {opened, t(ZPF_TEXT("Cannot open home Trash location")) + ": " +
                        (message[0] ? std::string(message.c_str()) : t(zpfm_strerror(opened)))};
  zpf::WalkFd home{homeFd};
  struct stat homeStat{};
  if (::fstat(home.fd, &homeStat) < 0)
    return failed(t, ZPF_TEXT("Cannot open home Trash location"), errno);
  const std::string base = resolved;
  std::string restore = original;
  zpf::WalkFd trash{-1};
  std::string trashPath;
  if (source.st_dev == homeStat.st_dev) {
    // Never the Trash itself, a folder holding it, or an item in it.
    if (base == real || under(base, real) || real == base + "/Trash" || under(real, base + "/Trash"))
      return failed(t, ZPF_TEXT("Source overlaps Trash"), EINVAL);
    trashPath = base + "/Trash";
    trash.fd = privateFolder(home.fd, "Trash");
  } else {
    const std::string top = folder.empty() ? std::string() : mountPoint(real);
    if (top.empty())
      return failed(t, ZPF_TEXT("Cannot locate source mount Trash"), EXDEV);
    if (real == top || (top != "/" && !under(real, top)))
      return failed(t, ZPF_TEXT("Source overlaps mount Trash"), EINVAL);
    restore = top == "/" ? real.substr(1) : real.substr(top.size() + 1);
    // Never .Trash, which holds the other users' Trash too.
    if (restore == ".Trash")
      return failed(t, ZPF_TEXT("Source overlaps mount Trash"), EINVAL);
    zpf::WalkFd mount{mountFolder(top)};
    if (mount.fd < 0)
      return failed(t, ZPF_TEXT("Cannot open source mount"), errno);
    // $topdir/.Trash/$uid when .Trash is a sticky folder, not a link; else
    // $topdir/.Trash-$uid.
    const std::string uid = std::to_string(::geteuid());
    std::string chosen;
    zpf::WalkFd shared{zpf::open_folder(mount.fd, ".Trash", O_NOFOLLOW)};
    struct stat st{};
    if (shared.fd >= 0 && !::fstat(shared.fd, &st) && (st.st_mode & S_ISVTX)) {
      chosen = ".Trash/" + uid;
      trashPath = (top == "/" ? "" : top) + "/" + chosen;
      trash.fd = privateFolder(shared.fd, uid.c_str());
    }
    if (trash.fd < 0) {
      chosen = ".Trash-" + uid;
      trashPath = (top == "/" ? "" : top) + "/" + chosen;
      trash.fd = privateFolder(mount.fd, chosen.c_str());
    }
    // Never the Trash chosen, a folder holding it, or an item in it, whole
    // names compared: .Trash-report.txt is any other item.
    if (restore == chosen || under(restore, chosen) || under(chosen, restore))
      return failed(t, ZPF_TEXT("Source overlaps mount Trash"), EINVAL);
  }
  if (trash.fd < 0)
    return failed(t, ZPF_TEXT("Cannot open private Trash"), errno);
  // Each folder on its own, so the reason is its own.
  zpf::WalkFd files{privateFolder(trash.fd, "files")};
  if (files.fd < 0) {
    const int e = errno;
    return failed(t, ZPF_TEXT("Cannot open Trash folder %1"), e, (trashPath + "/files").c_str());
  }
  zpf::WalkFd info{privateFolder(trash.fd, "info")};
  if (info.fd < 0) {
    const int e = errno;
    return failed(t, ZPF_TEXT("Cannot open Trash folder %1"), e, (trashPath + "/info").c_str());
  }
  struct stat destination{};
  if (::fstat(files.fd, &destination) < 0 || destination.st_dev != source.st_dev)
    return failed(t, ZPF_TEXT("Trash is on another filesystem"), EXDEV);
  const std::string record =
      "[Trash Info]\nPath=" + percent(restore) + "\nDeletionDate=" + deletionDate() + "\n";
  for (int attempt = 0; attempt < 128; ++attempt) {
    // A readable name when it fits; another is checked as well.
    const std::string name = attempt == 0 && leaf.size() <= 240 ? leaf : randomName();
    const std::string meta = name + ".trashinfo";
    zpf::WalkFd reserved{
        zpf::os::openat(info.fd, meta.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)};
    if (reserved.fd < 0) {
      if (errno == EEXIST)
        continue;
      return failed(t, ZPF_TEXT("Cannot reserve Trash metadata"), errno);
    }
    bool ready = writeAll(reserved.fd, record) && !::fsync(reserved.fd) && !::fsync(info.fd);
    if (ready && !zpf::rename_exclusive(parent.fd, leaf.c_str(), files.fd, name.c_str()))
      return {ZPFM_OK, {}};
    const int saved = errno;
    // The record is ours, made exclusively; no other is ever removed.
    if (zpf::os::unlinkat(info.fd, meta.c_str(), 0) < 0) {
      const int cleaning = errno;
      auto first = failed(t, ZPF_TEXT("Cannot move item safely to Trash"), saved);
      return {
          first.result,
          first.text + "\n" +
              failed(t, ZPF_TEXT("Cannot clean failed Trash reservation; source unchanged"), cleaning).text};
    }
    if (ready && saved == EEXIST)
      continue;
    return failed(t, ZPF_TEXT("Cannot move item safely to Trash"), saved);
  }
  return failed(t, ZPF_TEXT("Cannot allocate unique Trash name"), EEXIST);
}
} // namespace

extern "C" int64_t zpf_trash_linux_abi_version(void) {
  return ZPF_TRASH_LINUX_ABI_VERSION;
}

extern "C" int64_t zpf_trash_move(const char *root, const char *name, ZpfTextLookup lookup, void *user,
                                  char *message, int64_t cap) {
  if (!root || root[0] != '/' || !name || cap < 0 || (!message && cap))
    return ZPFM_ERR_INVALID_ARG;
  if (message && cap)
    *message = 0;
  return zpf::entry([&]() -> int64_t {
    const auto outcome = move(root, name, zpf::Text{lookup, user});
    if (outcome.result != ZPFM_OK && message && cap)
      zpf::copyText(outcome.text, message, cap);
    return outcome.result;
  });
}
