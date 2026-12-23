// The Link dialog's policy for every frontend (zpfm_link.h): what it
// proposes, the link's folder and name from the fields as typed, what Link
// does with what is there, and why a link was not made.
#include "../os/os_edge.hpp"
#include "../../abi/link/zpfm_link.h"
#include "../../abi/navigation/zpfm_navigation.h"
#include "../../abi/text/zpfm_text.h"
#include "../../abi/transfer/zpfm_transfer_target.h"
#include "text.hpp"
#include "../os/system_result.hpp"
#include <algorithm>
#include <cerrno>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

extern "C" int64_t zpf_link_create_path(const char *base, const char *from, const char *target,
                                        int64_t kind) {
  if (!base || base[0] != '/' || !from || !target || (kind != ZPF_LINK_SYMBOLIC && kind != ZPF_LINK_HARD))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // The name is the last part as typed: a trailing '/' or a dot part never
    // turns into another name.
    const std::string path = from;
    const auto slash = path.rfind('/');
    const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    if (name.empty() || name == "." || name == "..")
      return ZPFM_ERR_INVALID_ARG;
    const std::string typed = slash == std::string::npos ? "." : slash == 0 ? "/" : path.substr(0, slash);
    const int64_t size = zpf_navigation_absolute(base, typed.c_str(), nullptr, 0);
    if (size < 0)
      return size;
    std::string folder(static_cast<size_t>(size), '\0');
    const int64_t filled = zpf_navigation_absolute(base, typed.c_str(), folder.data(), size);
    if (filled != size)
      return filled < 0 ? filled : ZPFM_ERR_INTERNAL;
    folder.resize(static_cast<size_t>(size) - 1);
    if (kind == ZPF_LINK_SYMBOLIC) {
      // As upstream's SetReparseData: a link already there takes the new
      // target, a file or folder there is never turned into a link, and with
      // nothing there the folders it needs are made.
      const std::string path = folder + (folder == "/" ? "" : "/") + name;
      struct stat item{};
      if (!zpf::os::lstat(path.c_str(), &item))
        return S_ISLNK(item.st_mode) ? zpf_link_retarget(folder.c_str(), name.c_str(), target)
                                     : ZPFM_ERR_EXISTS;
      // An empty target removes a link; with no link there, as upstream's
      // DeleteReparseData, nothing is found.
      if (!*target)
        return errno == ENOENT || errno == ENOTDIR ? ZPFM_ERR_NOT_FOUND : zpf::read_result(errno);
      // Out of memory, a raw name's copy for the system included, is said as
      // such: the link's own call need not meet it again.
      if (errno == ENOMEM)
        return ZPFM_ERR_NO_MEM;
      if (errno == ENOENT) {
        // The folders made are removed again when the link is not made. What
        // that takes, the folder as the system's bytes, is copied before
        // anything changes: nothing allocates or converts once a folder or
        // the link is made.
        std::string made = zpf::os::native(folder), there = made;
        struct stat st{};
        while (there != "/" && zpf::os::stat_native(there.c_str(), &st)) {
          // A folder that cannot be examined ends it before anything is made.
          if (errno != ENOENT)
            return zpf::read_result(errno);
          there.resize(std::max<size_t>(there.rfind('/'), 1));
        }
        int64_t result = zpf_transfer_target_make(ZPF_TARGET_NAME, path.c_str());
        // A file in the way of a folder: the path is not found, as upstream says.
        if (result == ZPFM_ERR_EXISTS)
          result = ZPFM_ERR_NOT_FOUND;
        if (result == ZPFM_OK)
          result = zpf_link_create(folder.c_str(), name.c_str(), target, kind);
        for (; result != ZPFM_OK && made.size() > there.size();
             made.resize(std::max<size_t>(made.rfind('/'), 1)))
          zpf::os::rmdir_native(made.c_str());
        return result;
      }
    }
    return zpf_link_create(folder.c_str(), name.c_str(), target, kind);
  });
}

extern "C" int64_t zpf_link_proposal(const char *item, const char *other, int64_t field, ZpfTextLookup lookup,
                                     void *user, char *out, int64_t capacity) {
  if (!item || item[0] != '/' || capacity < 0 || (!out && capacity) || field < ZPF_LINK_FROM ||
      field > ZPF_LINK_CURRENT)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    struct stat st{};
    // An item gone since it was listed, or that cannot be examined, proposes
    // nothing, as upstream's.
    if (zpf::os::lstat(item, &st))
      return zpf::copyText("", out, capacity);
    if (S_ISLNK(st.st_mode)) {
      // A link is opened to change it: itself, and its target as stored.
      if (field == ZPF_LINK_FROM)
        return zpf::copyText(item, out, capacity);
      std::string target;
      const int error = zpf::os::readlink(item, target) ? errno : 0;
      if (field == ZPF_LINK_TO || !error)
        return zpf::copyText(target, out, capacity);
      // As upstream's OnInit for link data it cannot read.
      const zpf::Text t{lookup, user};
      return zpf::copyText(t(ZPF_TEXT("ERROR: %1"), (target + " : " + zpf::error_text(error, t)).c_str()),
                           out, capacity);
    }
    if (field == ZPF_LINK_TO)
      return zpf::copyText(item, out, capacity);
    if (field == ZPF_LINK_CURRENT)
      return zpf::copyText("", out, capacity);
    std::string folder;
    if (other && *other == '/')
      folder = other;
    else {
      folder = item;
      folder.resize(folder.rfind('/'));
    }
    if (folder.empty() || folder.back() != '/')
      folder += '/';
    return zpf::copyText(folder, out, capacity);
  });
}

extern "C" int64_t zpf_link_default_kind(const char *path) {
  struct stat item{};
  if (!path || zpf::os::lstat(path, &item) || S_ISDIR(item.st_mode) || S_ISLNK(item.st_mode) ||
      !(zpf_link_caps() & ZPF_LINK_CAP_HARD))
    return ZPF_LINK_SYMBOLIC;
  return ZPF_LINK_HARD;
}

extern "C" int64_t zpf_link_failure_text(int64_t result, ZpfTextLookup lookup, void *user, char *out,
                                         int64_t capacity) {
  if (capacity < 0 || (!out && capacity) || result == ZPFM_OK)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    const char *reason = nullptr;
    switch (result) {
    case ZPF_LINK_ERR_CROSS_DEVICE:
      reason = ZPF_TEXT(
          "Hard links cannot cross filesystems. Choose Symbolic Link or a destination on the same filesystem.");
      break;
    case ZPF_LINK_ERR_PERMISSION:
      reason = ZPF_TEXT("Permission denied or read-only filesystem. Nothing was changed.");
      break;
    case ZPFM_ERR_EXISTS:
      reason = ZPF_TEXT("The destination already exists. Choose a new link name; nothing was replaced.");
      break;
    case ZPFM_ERR_NOT_SUPPORTED:
      reason = ZPF_TEXT("A hard-link target must be a regular file, not a folder or symbolic link.");
      break;
    case ZPFM_ERR_INVALID_ARG:
      reason = ZPF_TEXT("Enter a valid new link name and a nonempty target.");
      break;
    default:
      return zpf::copyText(t(zpfm_strerror(result)), out, capacity);
    }
    return zpf::copyText(t(reason), out, capacity);
  });
}
