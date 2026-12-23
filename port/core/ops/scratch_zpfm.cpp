// The managed scratch store shared by both frontends (port/abi/scratch/zpfm_scratch.h).
#include "../os/os_edge.hpp"
#include "../../abi/scratch/zpfm_scratch.h"
#include "../../abi/trash/zpfm_trash.h"
#include "../../../vendor/7zip/CPP/Common/Wildcard.h"
#include "../../../vendor/7zip/CPP/Windows/FileFind.h"
#include "../../../vendor/7zip/CPP/Windows/PropVariantConv.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/PropIDUtils.h"
#include "../models/display_text.hpp"
#include "../os/folder_walk.hpp"
#include "../os/native_stat.hpp"
#include "../os/system_result.hpp"
#include "../models/text.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <fcntl.h>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <random>
#include <set>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

constexpr int kFolder = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
const char *const kCategories[] = {nullptr, "exports", "mail", "recovery"};

// Why a folder of the store cannot be used: an errno, or one of these.
enum Reason {
  kErrno,
  kLink,
  kOwner,
  kWritable,
  kDevice,
  kMount,
  kChanged,
  kActive,
  kForeign
};

struct Failure {
  Reason reason = kErrno;
  int error = 0;
  std::string path;
};

int64_t result(const Failure &f) {
  switch (f.reason) {
  case kErrno:
    return f.error == ENOMEM   ? ZPFM_ERR_NO_MEM
           : f.error == EINVAL ? ZPFM_ERR_INVALID_ARG
           : f.error == ENOENT ? ZPFM_ERR_NOT_FOUND
                               : zpf::write_result(f.error);
  case kChanged:
  case kActive:
    return ZPFM_ERR_CHANGED;
  default:
    return ZPFM_ERR_ACCESS;
  }
}

std::string reason_text(const Failure &f, const zpf::Text &t) {
  switch (f.reason) {
  case kLink:
    return t(ZPF_TEXT("The folder is a symbolic link"));
  case kOwner:
    return t(ZPF_TEXT("The folder belongs to another user"));
  case kWritable:
    return t(ZPF_TEXT("Other users can change the folder"));
  case kDevice:
    return t(ZPF_TEXT("The folder is on another device"));
  case kMount:
    return t(ZPF_TEXT("The folder is a mount point"));
  case kChanged:
    return t(ZPF_TEXT("The folder changed while it was in use"));
  case kActive:
    return t(ZPF_TEXT("The folder is in use by a running 7zpfm"));
  case kForeign:
    return t(ZPF_TEXT("The folder holds data 7zpfm did not make"));
  default:
    return zpf::error_text(f.error, t);
  }
}

// Why the folder name in dir (lstat st) is never entered: it is the root of a
// mount (zpf::mount_root), on another device than the store's or a mount of
// the store's own filesystem. kErrno when it is neither.
Reason mount_reason(int dir, const char *name, const struct stat &st, dev_t device) {
  return st.st_dev != device ? kDevice : zpf::mount_root(dir, name, st, device) ? kMount : kErrno;
}

// "<reason> : <folder>", as upstream gives a reason and its path; none for
// out of memory, which the result's own words say (zpfm_scratch.h).
std::string failure_text(const Failure &f, const zpf::Text &t) {
  if (f.reason == kErrno && f.error == ENOMEM)
    return {};
  return reason_text(f, t) + " : " + f.path;
}

// The failure's result, its text in message. Out of memory while wording it
// is out of memory, with no text.
int64_t report(const Failure &f, const zpf::Text &t, char *message, int64_t cap) {
  if (message && cap > 0) {
    try {
      zpf::copyText(failure_text(f, t), message, cap);
    } catch (...) {
      message[0] = 0;
      return zpf::abi_exception();
    }
  }
  return result(f);
}

struct Fd {
  int n = -1;
  Fd() = default;
  explicit Fd(int v) : n(v) {}
  Fd(const Fd &) = delete;
  Fd &operator=(const Fd &) = delete;
  Fd(Fd &&o) noexcept : n(o.n) { o.n = -1; }
  Fd &operator=(Fd &&o) noexcept {
    std::swap(n, o.n);
    return *this;
  }
  ~Fd() {
    if (n >= 0)
      ::close(n);
  }
  int release() {
    const int v = n;
    n = -1;
    return v;
  }
};

bool same(const struct stat &a, const struct stat &b) {
  return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

bool valid_name(const std::string &name) {
  return !name.empty() && name != "." && name != ".." && name.find('/') == std::string::npos;
}

// The folder name in at, made 0700 with create, opened without following a
// link: owned by this user and not writable by group or others.
Fd private_folder(int at, const std::string &name, bool create, const std::string &path, Failure &f,
                  struct stat *info = nullptr) {
  if (create && zpf::os::mkdirat(at, name.c_str(), 0700) && errno != EEXIST) {
    f = {kErrno, errno, path};
    return Fd();
  }
  Fd fd(zpf::os::openat(at, name.c_str(), kFolder));
  if (fd.n < 0) {
    const int error = errno;
    struct stat st{};
    if ((error == ELOOP || error == ENOTDIR || error == EMLINK) &&
        !zpf::os::fstatat(at, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) && S_ISLNK(st.st_mode))
      f = {kLink, 0, path};
    else
      f = {kErrno, error, path};
    return fd;
  }
  struct stat st{};
  if (::fstat(fd.n, &st)) {
    f = {kErrno, errno, path};
    return Fd();
  }
  if (st.st_uid != ::geteuid()) {
    f = {kOwner, 0, path};
    return Fd();
  }
  if (st.st_mode & 0022) {
    f = {kWritable, 0, path};
    return Fd();
  }
  if (info)
    *info = st;
  return fd;
}

// The base folder: its missing folders made (0700) through any links, as the
// user's own configuration, then resolved and opened.
Fd open_base(const char *base, bool create, std::string &resolved, Failure &f) {
  const std::string path = base ? base : "";
  if (path.empty() || path[0] != '/') {
    f = {kErrno, EINVAL, path};
    return Fd();
  }
  Failure made;
  if (create) {
    for (size_t at = path.find('/', 1);; at = path.find('/', at + 1)) {
      const std::string prefix = path.substr(0, at);
      if (!prefix.empty() && zpf::os::mkdir(prefix.c_str(), 0700) && errno != EEXIST && made.path.empty())
        made = {kErrno, errno, prefix};
      if (at == std::string::npos)
        break;
    }
  }
  if (zpf::os::realpath(path.c_str(), resolved)) {
    if (errno == ENOMEM)
      throw std::bad_alloc();
    f = made.path.empty() ? Failure{kErrno, errno, path} : made;
    return Fd();
  }
  Fd fd(zpf::os::open(resolved.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
  if (fd.n < 0)
    f = {kErrno, errno, resolved};
  return fd;
}

// A name no other folder is likely to have, for session-* and item-*.
std::string unique_name(const char *prefix) {
  static std::atomic<uint64_t> counter{0};
  static const char digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
  uint64_t a = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
  uint64_t b = (static_cast<uint64_t>(::getpid()) << 32) ^ ++counter;
  try {
    std::random_device device;
    a ^= (static_cast<uint64_t>(device()) << 32) | device();
    b ^= (static_cast<uint64_t>(device()) << 32) | device();
  } catch (const std::bad_alloc &) {
    throw;
  } catch (...) { // no random device: the clock, the process and the counter
  }
  std::string name = prefix;
  for (int i = 0; i < 16; ++i) {
    uint64_t &v = i < 8 ? a : b;
    name += digits[v % 36];
    v = v / 36 ^ (v << 29);
  }
  return name;
}

// A new folder name-* in at, 0700.
std::string make_unique(int at, const char *prefix, const std::string &parent, Failure &f) {
  for (int attempt = 0; attempt < 100; ++attempt) {
    std::string name = unique_name(prefix);
    if (!zpf::os::mkdirat(at, name.c_str(), 0700))
      return name;
    if (errno != EEXIST) {
      f = {kErrno, errno, parent + "/" + name};
      return {};
    }
  }
  f = {kErrno, EEXIST, parent};
  return {};
}

// An entry point's body (zpf::entry): a failure it throws leaves no message.
template <class F> int64_t guarded(F &&body, char *message, int64_t cap) {
  return zpf::entry([&]() -> int64_t {
    try {
      return body();
    } catch (...) {
      if (message && cap > 0)
        message[0] = 0;
      throw;
    }
  });
}

int64_t copy_path(const std::string &path, char *out, int64_t cap) {
  if (!out || cap < static_cast<int64_t>(path.size()) + 1)
    return ZPFM_ERR_NAME_TOO_LONG;
  zpf::copyText(path, out, cap);
  return ZPFM_OK;
}

// The empty folder name, just made in at, removed again unless its owner
// keeps it: a failure before then, a throw included, leaves no folder (and,
// with path, no path).
struct Made {
  int at;
  const std::string &name;
  char *path = nullptr;
  bool kept = false;
  ~Made() {
    if (kept)
      return;
    zpf::os::unlinkat(at, name.c_str(), AT_REMOVEDIR);
    if (path)
      path[0] = 0;
  }
};

} // namespace

struct ZpfScratch {
  std::mutex mutex;
  std::string root;    // the store, resolved
  std::string session; // its name in root
  Fd rootFd;
  Fd lease; // the session folder, flocked
  struct stat rootInfo{};
  struct stat sessionInfo{};
  std::map<std::string, struct stat> items; // made here, not yet discarded

  // The session folder is still the one leased, under the store's path.
  // One that has gone says so.
  bool check(Failure &f) const {
    struct stat now{}, named{};
    if (zpf::os::stat(root.c_str(), &now)) {
      f = {kErrno, errno, root};
      return false;
    }
    if (!same(now, rootInfo)) {
      f = {kChanged, 0, root};
      return false;
    }
    if (zpf::os::fstatat(rootFd.n, session.c_str(), &named, AT_SYMLINK_NOFOLLOW)) {
      f = {kErrno, errno, root + "/" + session};
      return false;
    }
    if (!same(named, sessionInfo)) {
      f = {kChanged, 0, root + "/" + session};
      return false;
    }
    return true;
  }
};

namespace {
// A session that keeps nothing leaves nothing behind: as it closes, or as the
// process exits with it open (each frontend keeps its session for the
// process), its empty category folders go, then its folder if that is empty.
// What holds something stays, with its session, for Delete Temporary Files.
void removeIfEmpty(const ZpfScratch &s) {
  if (s.lease.n >= 0)
    for (const char *kind : kCategories)
      if (kind)
        zpf::os::unlinkat(s.lease.n, kind, AT_REMOVEDIR);
  if (s.rootFd.n >= 0 && !s.session.empty())
    zpf::os::unlinkat(s.rootFd.n, s.session.c_str(), AT_REMOVEDIR);
}
// The sessions open in this process. Never freed: a session closed after
// the exit handler ran still finds it.
struct Sessions {
  std::mutex lock;
  std::set<ZpfScratch *> open;
};
Sessions &sessions() {
  static Sessions *const all = [] {
    auto *made = new Sessions;
    std::atexit([] {
      std::lock_guard<std::mutex> hold(sessions().lock);
      for (const auto *session : sessions().open)
        removeIfEmpty(*session);
      sessions().open.clear();
    });
    return made;
  }();
  return *all;
}
} // namespace

extern "C" int64_t zpf_scratch_abi_version(void) {
  return ZPF_SCRATCH_ABI_VERSION;
}

extern "C" int64_t zpf_scratch_base_open(const char *base, int64_t create, int *fd, char *resolved,
                                         int64_t cap, ZpfTextLookup lookup, void *user, char *message,
                                         int64_t mcap) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        if (fd)
          *fd = -1;
        if (!fd)
          return ZPFM_ERR_INVALID_ARG;
        std::string path;
        Failure f;
        Fd folder = open_base(base, create != 0, path, f);
        if (folder.n < 0)
          return report(f, t, message, mcap);
        if (resolved && copy_path(path, resolved, cap) != ZPFM_OK)
          return ZPFM_ERR_NAME_TOO_LONG;
        *fd = folder.release();
        return ZPFM_OK;
      },
      message, mcap);
}

extern "C" int64_t zpf_scratch_open(const char *base, const char *leaf, ZpfScratch **out,
                                    ZpfTextLookup lookup, void *user, char *message, int64_t mcap) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        if (!out)
          return ZPFM_ERR_INVALID_ARG;
        *out = nullptr;
        const std::string name = leaf ? leaf : "";
        std::string resolved;
        Failure f;
        if (!valid_name(name))
          return report({kErrno, EINVAL, std::string(base ? base : "") + "/" + name}, t, message, mcap);
        Fd baseFd = open_base(base, true, resolved, f);
        if (baseFd.n < 0)
          return report(f, t, message, mcap);
        auto s = std::make_unique<ZpfScratch>();
        s->root = resolved + "/" + name;
        s->rootFd = private_folder(baseFd.n, name, true, s->root, f, &s->rootInfo);
        if (s->rootFd.n < 0)
          return report(f, t, message, mcap);
        s->session = make_unique(s->rootFd.n, "session-", s->root, f);
        if (s->session.empty())
          return report(f, t, message, mcap);
        // A session that cannot be leased or listed is not left behind.
        Made made{s->rootFd.n, s->session};
        const std::string path = s->root + "/" + s->session;
        s->lease = private_folder(s->rootFd.n, s->session, false, path, f, &s->sessionInfo);
        if (s->lease.n >= 0 && ::flock(s->lease.n, LOCK_EX | LOCK_NB)) {
          f = {kErrno, errno, path};
          s->lease = Fd();
        }
        if (s->lease.n < 0)
          return report(f, t, message, mcap);
        {
          std::lock_guard<std::mutex> hold(sessions().lock);
          sessions().open.insert(s.get());
        }
        made.kept = true;
        *out = s.release();
        return ZPFM_OK;
      },
      message, mcap);
}

extern "C" void zpf_scratch_close(ZpfScratch *session) {
  if (!session)
    return;
  removeIfEmpty(*session);
  // Erasing allocates nothing. A lock that cannot be taken leaves the entry
  // in the list, so the session is not freed: the exit handler finds it whole.
  // (The list itself was made when the session opened.)
  try {
    std::lock_guard<std::mutex> hold(sessions().lock);
    sessions().open.erase(session);
  } catch (...) {
    return;
  }
  delete session;
}

extern "C" int64_t zpf_scratch_root(const ZpfScratch *session, char *path, int64_t cap) {
  if (!session)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::copyText(session->root, path, cap);
}

// The scenario adapters' seam (zpf_scratch_item_fault): empty in the
// application. An item made takes nothing, and no item is discarded.
static int zpfItemFault = 0;

extern "C" void zpf_scratch_item_fault(int64_t error) {
  zpfItemFault = int(error);
}

extern "C" int64_t zpf_scratch_item(ZpfScratch *session, int64_t category, char *path, int64_t cap,
                                    ZpfTextLookup lookup, void *user, char *message, int64_t mcap) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        if (!session || category < ZPF_SCRATCH_EXPORTS || category > ZPF_SCRATCH_RECOVERY || !path ||
            cap <= 0)
          return ZPFM_ERR_INVALID_ARG;
        path[0] = 0;
        std::lock_guard<std::mutex> lock(session->mutex);
        Failure f;
        if (!session->check(f))
          return report(f, t, message, mcap);
        const std::string kind = kCategories[category];
        const std::string folder = session->root + "/" + session->session + "/" + kind;
        Fd fd = private_folder(session->lease.n, kind, true, folder, f);
        if (fd.n < 0)
          return report(f, t, message, mcap);
        const std::string name = make_unique(fd.n, "item-", folder, f);
        if (name.empty())
          return report(f, t, message, mcap);
        // An item the session does not hold goes, and no path is given.
        Made made{fd.n, name, path};
        const std::string item = folder + "/" + name;
        struct stat st{};
        if (zpf::os::fstatat(fd.n, name.c_str(), &st, AT_SYMLINK_NOFOLLOW) ||
            copy_path(item, path, cap) != ZPFM_OK) {
          const int error = errno;
          return item.size() + 1 > static_cast<size_t>(cap) ? ZPFM_ERR_NAME_TOO_LONG
                                                            : report({kErrno, error, item}, t, message, mcap);
        }
        session->items[item] = st;
        made.kept = true;
        if (zpfItemFault)
          zpf::os::fchmodat(fd.n, name.c_str(), 0500, 0);
        return ZPFM_OK;
      },
      message, mcap);
}

extern "C" int64_t zpf_scratch_discard(ZpfScratch *session, const char *path, ZpfTextLookup lookup,
                                       void *user, char *message, int64_t mcap) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        if (!session || !path)
          return ZPFM_ERR_INVALID_ARG;
        std::lock_guard<std::mutex> lock(session->mutex);
        const std::string item = path;
        const auto known = session->items.find(item);
        const std::string prefix = session->root + "/" + session->session + "/";
        if (known == session->items.end() || item.compare(0, prefix.size(), prefix))
          return ZPFM_ERR_INVALID_ARG;
        if (zpfItemFault)
          return report({kErrno, zpfItemFault, item}, t, message, mcap);
        const auto slash = item.find('/', prefix.size());
        const std::string kind = item.substr(prefix.size(), slash - prefix.size());
        const std::string name = item.substr(slash + 1);
        Failure f;
        if (!session->check(f))
          return report(f, t, message, mcap);
        Fd fd = private_folder(session->lease.n, kind, false, prefix + kind, f);
        if (fd.n < 0 && f.reason == kErrno && f.error == ENOENT) {
          session->items.erase(known); // gone with its category
          return ZPFM_OK;
        }
        if (fd.n < 0)
          return report(f, t, message, mcap);
        struct stat st{};
        if (zpf::os::fstatat(fd.n, name.c_str(), &st, AT_SYMLINK_NOFOLLOW)) {
          if (errno == ENOENT) {
            session->items.erase(known);
            return ZPFM_OK;
          }
          return report({kErrno, errno, item}, t, message, mcap);
        }
        if (!S_ISDIR(st.st_mode) || !same(st, known->second))
          return report({kChanged, 0, item}, t, message, mcap);
        // Owner rwx back for the folder itself, then everything in it.
        zpf::open_up(fd.n, name.c_str(), st);
        Fd folder(zpf::os::openat(fd.n, name.c_str(), kFolder));
        struct stat now{};
        if (folder.n < 0 || ::fstat(folder.n, &now) || !same(now, st))
          return report(folder.n < 0 ? Failure{kErrno, errno, item} : Failure{kChanged, 0, item}, t, message,
                        mcap);
        // Where a mode cannot be changed by name (no AT_SYMLINK_NOFOLLOW for
        // modes), by its descriptor.
        zpf::open_up(folder.n);
        std::string failed;
        int error = zpf::remove_contents(folder.n, true, &session->sessionInfo.st_dev, &failed);
        if (error == ENOMEM)
          throw std::bad_alloc();
        if (error)
          return report({kErrno, error, failed.empty() ? item : item + "/" + failed}, t, message, mcap);
        folder = Fd();
        if (zpf::os::fstatat(fd.n, name.c_str(), &now, AT_SYMLINK_NOFOLLOW) || !same(now, st))
          return report({kChanged, 0, item}, t, message, mcap);
        if (zpf::os::unlinkat(fd.n, name.c_str(), AT_REMOVEDIR))
          return report({kErrno, errno, item}, t, message, mcap);
        session->items.erase(known);
        return ZPFM_OK;
      },
      message, mcap);
}

namespace {

int64_t category_state(const std::string &name) {
  return name == "exports"    ? ZPF_SCRATCH_STATE_EXPORTS
         : name == "mail"     ? ZPF_SCRATCH_STATE_MAIL
         : name == "recovery" ? ZPF_SCRATCH_STATE_RECOVERY
                              : ZPF_SCRATCH_STATE_UNKNOWN;
}

bool protected_state(int64_t state) {
  return state == ZPF_SCRATCH_STATE_ACTIVE || state == ZPF_SCRATCH_STATE_UNKNOWN ||
         state == ZPF_SCRATCH_STATE_UNSAFE;
}

// Upstream's BrowseDialog2 counts a folder's files and folders up to these.
constexpr uint64_t kFilesLimit = 2000, kFoldersLimit = 200;

// A row of Delete Temporary Files' list.
struct ListRow {
  std::string name;
  bool parent = false, folder = false, link = false;
  int64_t state = 0;
  bool kept = false, recovery = false; // holds mail or recovery data; recovery copies among it
  std::string refusal;                 // why Delete refuses it; empty when it may go
  struct stat info{};                  // as lstat gives it
  uint64_t size = 0, files = 0, folders = 0, entries = 0;
  bool interrupted = false;
  std::string sub; // Name-2: the first entry, shown when it is the only one
  size_t order = 0;
};

uint64_t ticks(const struct stat &st) {
  const timespec &t = zpf::stat_mtime(st);
  const int64_t seconds = int64_t(t.tv_sec) + INT64_C(11644473600);
  return seconds < 0 ? 0 : uint64_t(seconds) * 10000000 + uint64_t(t.tv_nsec) / 100;
}

// Upstream's Browse_ConvertSizeToString: bytes, then KB, MB and GB, each from
// 10000 of the smaller unit, truncated.
std::string browse_size(uint64_t v) {
  const char *unit = nullptr;
  if (v >= (uint64_t(10000) << 20)) {
    v >>= 30;
    unit = " GB";
  } else if (v >= (uint64_t(10000) << 10)) {
    v >>= 20;
    unit = " MB";
  } else if (v >= 10000) {
    v >>= 10;
    unit = " KB";
  }
  return std::to_string(v) + (unit ? unit : "");
}

// Out of memory, the system's or a name's whose converted copy cannot be
// made (os_edge.hpp, Native), ends a listing, as list_names ends it: no
// count is cut short for it, and no row taken for unsafe or foreign.
void end_on_out_of_memory(int error) {
  if (error == ENOMEM)
    throw std::bad_alloc();
}
void end_on_out_of_memory(const Failure &f) {
  if (f.reason == kErrno)
    end_on_out_of_memory(f.error);
}

// Upstream's CBrowseEnumerator: the entries of the folder name in dir, read
// one at a time as the system gives them, then below each folder that is not
// a link, until the limits, where reading stops; on the device given. A
// folder that cannot be read counts what was read; out of memory ends the
// count (end_on_out_of_memory).
void count(int dir, const std::string &name, dev_t device, ListRow &row) {
  zpf::FolderChain chain(dir);
  if (const int error = chain.enter(name.c_str(), &row.info)) {
    end_on_out_of_memory(error);
    return;
  }
  const auto limit = [&] {
    return row.files >= kFilesLimit || row.folders >= kFoldersLimit;
  };
  struct Frame {
    std::vector<std::string> folders;
    size_t next = 0;
  };
  std::vector<Frame> frames;
  // One folder's entries, its folders kept to go into; false once the
  // limits are reached.
  const auto scan = [&](unsigned level) {
    Frame frame;
    zpf::FolderNames names(chain.fd());
    for (std::string entry; names.next(entry);) {
      struct stat st{};
      if (zpf::os::fstatat(chain.fd(), entry.c_str(), &st, AT_SYMLINK_NOFOLLOW)) {
        end_on_out_of_memory(errno);
        continue;
      }
      if (level == 0 && row.entries++ == 0)
        row.sub = entry;
      if (S_ISDIR(st.st_mode)) {
        ++row.folders;
        if (!zpf::mount_root(chain.fd(), entry.c_str(), st, device))
          frame.folders.push_back(entry);
      } else {
        ++row.files;
        row.size += uint64_t(st.st_size);
      }
      if ((level != 0 || row.entries > 1) && limit()) {
        row.interrupted = true;
        return false;
      }
    }
    frames.push_back(std::move(frame));
    return true;
  };
  if (!scan(0))
    return;
  while (!frames.empty()) {
    auto &frame = frames.back();
    if (frame.next == frame.folders.size()) {
      frames.pop_back();
      if (frames.empty())
        continue;
      if (const int error = chain.leave()) {
        end_on_out_of_memory(error);
        return;
      }
      continue;
    }
    if (limit()) {
      row.interrupted = true;
      return;
    }
    const std::string entry = frame.folders[frame.next++];
    if (const int error = chain.enter(entry.c_str())) {
      end_on_out_of_memory(error);
      continue;
    }
    if (!scan(unsigned(frames.size())))
      return;
  }
}

std::string state_words(int64_t state, const zpf::Text &t) {
  switch (state) {
  case ZPF_SCRATCH_STATE_ACTIVE:
    return t(ZPF_TEXT("Running"));
  case ZPF_SCRATCH_STATE_ENDED:
    return t(ZPF_TEXT("Ended"));
  case ZPF_SCRATCH_STATE_EXPORTS:
    return t(ZPF_TEXT("Exports"));
  case ZPF_SCRATCH_STATE_MAIL:
    return t(ZPF_TEXT("Mail attachments"));
  case ZPF_SCRATCH_STATE_RECOVERY:
    return t(ZPF_TEXT("Recovery copies"));
  case ZPF_SCRATCH_STATE_UNSAFE:
    return t(ZPF_TEXT("Unsafe"));
  case ZPF_SCRATCH_STATE_UNKNOWN:
    return t(ZPF_TEXT("Unknown data"));
  default:
    return {};
  }
}

std::string join(const std::vector<std::string> &parts, size_t n) {
  std::string out;
  for (size_t i = 0; i < n && i < parts.size(); ++i)
    out += (i ? "/" : "") + parts[i];
  return out;
}

// The relative path's components: none empty, ".", ".." or with a NUL.
bool split(const char *relative, std::vector<std::string> &parts) {
  const std::string path = relative ? relative : "";
  parts.clear();
  if (path.empty())
    return true;
  size_t at = 0;
  for (;;) {
    const size_t slash = path.find('/', at);
    const std::string part = path.substr(at, slash == std::string::npos ? std::string::npos : slash - at);
    if (!valid_name(part))
      return false;
    parts.push_back(part);
    if (slash == std::string::npos)
      return true;
    at = slash + 1;
  }
}

} // namespace

struct ZpfScratchList {
  std::string base, leaf, root; // the store's base as given, its leaf, and the store resolved
  std::vector<std::string> parts;
  std::vector<struct stat> chain; // the store, then each part, as listed
  int64_t level = 0;              // the listed folder's state (0 at the store's level)
  int64_t column = ZPF_SCRATCH_COL_MODIFIED;
  bool descending = false, utc = false;
  std::vector<ListRow> rows;
  std::string failure;
  std::string path(size_t row) const {
    const std::string here = join(parts, parts.size());
    return root + (here.empty() ? "" : "/" + here) + "/" + rows[row].name;
  }
};

namespace {

// What Delete says of a protected row.
std::string refusal(int64_t state, const std::string &reason, const zpf::Text &t) {
  switch (state) {
  case ZPF_SCRATCH_STATE_ACTIVE:
    return reason_text({kActive, 0, {}}, t);
  case ZPF_SCRATCH_STATE_UNKNOWN:
    return t(ZPF_TEXT("7zpfm did not make this item"));
  default:
    return reason;
  }
}

// A session's categories: foreign when one is not 7zpfm's (an unknown
// name, one unsafe, or one whose items cannot be read); kept and recovery
// as mail or recovery copies are in them. 0, or the errno of the session's
// own listing.
int session_categories(int session, dev_t device, const std::string &path, bool &foreign, bool &kept,
                       bool &recovery) {
  std::vector<std::string> categories;
  if (const int error = zpf::list_names(session, categories))
    return error;
  for (const auto &category : categories) {
    Failure f;
    struct stat content{};
    Fd sub = private_folder(session, category, false, path + "/" + category, f, &content);
    if (sub.n < 0)
      end_on_out_of_memory(f);
    if (sub.n < 0 || mount_reason(session, category.c_str(), content, device) != kErrno ||
        category_state(category) == ZPF_SCRATCH_STATE_UNKNOWN) {
      foreign = true;
      continue;
    }
    if (category == "exports")
      continue;
    std::vector<std::string> items;
    if (zpf::list_names(sub.n, items))
      foreign = true;
    else if (!items.empty()) {
      kept = true;
      recovery = recovery || category == "recovery";
    }
  }
  return 0;
}

// A session of the store: running or ended (holding mail or recovery data,
// or data 7zpfm did not make), or unsafe with its reason.
void probe_session(int rootFd, const std::string &path, const struct stat &store, ListRow &row,
                   const zpf::Text &t) {
  Failure f;
  struct stat info{};
  Fd session = private_folder(rootFd, row.name, false, path, f, &info);
  if (session.n < 0)
    end_on_out_of_memory(f);
  if (session.n >= 0) {
    if (const Reason mount = mount_reason(rootFd, row.name.c_str(), info, store.st_dev); mount != kErrno) {
      f = {mount, 0, path};
      session = Fd();
    }
  }
  if (session.n < 0) {
    row.state = ZPF_SCRATCH_STATE_UNSAFE;
    row.refusal = reason_text(f, t);
    return;
  }
  // A running session holds its lease; the probe's own lock goes with its
  // descriptor. A system that cannot lock it says nothing: in use.
  const bool active = ::flock(session.n, LOCK_EX | LOCK_NB) != 0;
  row.state = active ? ZPF_SCRATCH_STATE_ACTIVE : ZPF_SCRATCH_STATE_ENDED;
  bool foreign = false;
  if (const int error = session_categories(session.n, info.st_dev, path, foreign, row.kept, row.recovery)) {
    row.state = ZPF_SCRATCH_STATE_UNSAFE;
    row.refusal = reason_text({kErrno, error, path}, t);
    return;
  }
  if (active)
    row.refusal = refusal(ZPF_SCRATCH_STATE_ACTIVE, {}, t);
  else if (foreign)
    row.refusal = reason_text({kForeign, 0, path}, t);
}

// Upstream's CompareItems: ".." first, folders before files, then the column,
// then the order read; the direction turns all but the first two round. The
// order read makes it total, so a plain sort gives the same rows; it needs
// no buffer, which a stable sort would swallow the failure of.
void sort_rows(ZpfScratchList &list) {
  std::sort(list.rows.begin(), list.rows.end(), [&](const ListRow &a, const ListRow &b) {
    if (a.parent != b.parent)
      return a.parent;
    if (a.folder != b.folder)
      return a.folder;
    int r = 0;
    const auto cmp = [](auto x, auto y) {
      return x < y ? -1 : x > y ? 1 : 0;
    };
    switch (list.column) {
    case ZPF_SCRATCH_COL_NAME:
      r = CompareFileNames(a.name.c_str(), b.name.c_str());
      break;
    case ZPF_SCRATCH_COL_MODIFIED:
      r = cmp(ticks(a.info), ticks(b.info));
      break;
    case ZPF_SCRATCH_COL_SIZE:
      r = cmp(a.size, b.size);
      break;
    case ZPF_SCRATCH_COL_FILES:
      r = cmp(a.files, b.files);
      break;
    case ZPF_SCRATCH_COL_FOLDERS:
      r = cmp(a.folders, b.folders);
      break;
    case ZPF_SCRATCH_COL_NAME2: {
      const bool sa = a.entries == 1, sb = b.entries == 1;
      r = sa != sb ? (sa ? 1 : -1) : sa ? CompareFileNames(a.sub.c_str(), b.sub.c_str()) : 0;
      break;
    }
    case ZPF_SCRATCH_COL_STATE:
      r = cmp(a.state, b.state);
      break;
    }
    if (r == 0)
      r = cmp(a.order, b.order);
    return list.descending ? r > 0 : r < 0;
  });
}

// Opens the store and the listed folder again, each by the identity it was
// listed with: the store's descriptor in store, the folder's in folder, and
// the session's (held, with session nonzero) in lease. False with f set.
bool reopen(const ZpfScratchList &list, Fd &store, Fd &folder, Fd *lease, Failure &f) {
  std::string resolved;
  Fd baseFd = open_base(list.base.c_str(), false, resolved, f);
  if (baseFd.n < 0)
    return false;
  struct stat info{};
  store = private_folder(baseFd.n, list.leaf, false, list.root, f, &info);
  if (store.n < 0)
    return false;
  if (!same(info, list.chain[0])) {
    f = {kChanged, 0, list.root};
    return false;
  }
  folder = Fd(::dup(store.n));
  if (folder.n < 0) {
    f = {kErrno, errno, list.root};
    return false;
  }
  for (size_t i = 0; i < list.parts.size(); ++i) {
    const std::string path = list.root + "/" + join(list.parts, i + 1);
    Fd next(zpf::open_folder(folder.n, list.parts[i].c_str(), O_NOFOLLOW));
    if (next.n < 0) {
      f = {kErrno, errno, path};
      return false;
    }
    if (::fstat(next.n, &info)) {
      f = {kErrno, errno, path};
      return false;
    }
    if (!same(info, list.chain[i + 1])) {
      f = {kChanged, 0, path};
      return false;
    }
    if (i == 0 && lease && !list.parts[0].compare(0, 8, "session-")) {
      // The session must still have ended: held for the removal.
      Fd held(::dup(next.n));
      if (held.n < 0 || ::flock(held.n, LOCK_EX | LOCK_NB)) {
        f = held.n < 0 ? Failure{kErrno, errno, path} : Failure{kActive, 0, path};
        return false;
      }
      *lease = std::move(held);
    }
    folder = std::move(next);
  }
  return true;
}

// Removes one row from folder: a file or link, or a folder with everything
// in it, only while it is what was listed. A session row is held first.
bool remove_row(const ZpfScratchList &list, int folder, const ListRow &row, const std::string &path,
                Failure &f) {
  struct stat now{};
  if (zpf::os::fstatat(folder, row.name.c_str(), &now, AT_SYMLINK_NOFOLLOW)) {
    f = {kErrno, errno, path};
    return false;
  }
  if (!same(now, row.info)) {
    f = {kChanged, 0, path};
    return false;
  }
  if (!S_ISDIR(now.st_mode)) {
    if (zpf::os::unlinkat(folder, row.name.c_str(), 0)) {
      f = {kErrno, errno, path};
      return false;
    }
    return true;
  }
  zpf::open_up(folder, row.name.c_str(), now);
  Fd sub(zpf::os::openat(folder, row.name.c_str(), kFolder));
  struct stat opened{};
  if (sub.n < 0 || ::fstat(sub.n, &opened) || !same(opened, now)) {
    f = sub.n < 0 ? Failure{kErrno, errno, path} : Failure{kChanged, 0, path};
    return false;
  }
  if (list.parts.empty() && !row.name.compare(0, 8, "session-")) {
    if (::flock(sub.n, LOCK_EX | LOCK_NB)) {
      f = {kActive, 0, path};
      return false;
    }
    // Held: what it holds is checked again, as it is now.
    bool foreign = false, kept = false, recovery = false;
    if (const int error = session_categories(sub.n, opened.st_dev, path, foreign, kept, recovery)) {
      f = {kErrno, error, path};
      return false;
    }
    if (foreign) {
      f = {kForeign, 0, path};
      return false;
    }
  }
  zpf::open_up(sub.n);
  std::string failed;
  const int error = zpf::remove_contents(sub.n, true, &list.chain[0].st_dev, &failed);
  if (error == ENOMEM)
    throw std::bad_alloc();
  if (error) {
    f = {kErrno, error, failed.empty() ? path : path + "/" + failed};
    return false;
  }
  if (zpf::os::fstatat(folder, row.name.c_str(), &now, AT_SYMLINK_NOFOLLOW) || !same(now, opened)) {
    f = {kChanged, 0, path};
    return false;
  }
  if (zpf::os::unlinkat(folder, row.name.c_str(), AT_REMOVEDIR)) {
    f = {kErrno, errno, path};
    return false;
  }
  return true;
}

// Upstream's PrintProps: the name, its attributes, folders, files and size,
// its time; for a folder holding one entry, a line of dashes and that entry.
std::string properties(int folder, const ListRow &listed, dev_t device, const zpf::Text &t, bool utc,
                       Failure &f, const std::string &path) {
  ListRow row = listed;
  struct stat now{};
  if (zpf::os::fstatat(folder, row.name.c_str(), &now, AT_SYMLINK_NOFOLLOW)) {
    f = {kErrno, errno, path};
    return {};
  }
  row.info = now;
  row.files = row.folders = row.entries = row.size = 0;
  row.interrupted = false;
  row.sub.clear();
  if (S_ISDIR(now.st_mode))
    count(folder, row.name, device, row);
  else
    row.size = uint64_t(now.st_size);
  const auto prefix = [&](const char *label) {
    return "\n    " + t(label) + ": ";
  };
  const auto attributes = [&](const struct stat &st) {
    char text[64];
    ConvertWinAttribToString(text, NWindows::NFile::NFind::Get_WinAttribPosix_From_PosixMode(st.st_mode));
    return prefix(ZPF_TEXT("Attributes")) + text;
  };
  // As upstream's: the time as the list shows it, local or UTC.
  const auto modified = [&](const struct stat &st) {
    return prefix(ZPF_TEXT("Modified")) + zpf::time_text(ticks(st), 0, 0, kTimestampPrintLevel_SEC, utc);
  };
  const auto name = [](const std::string &n, const struct stat &st) {
    return n + (S_ISDIR(st.st_mode) ? "/" : "");
  };
  const std::string plus = row.interrupted ? "+" : "";
  std::string s = name(row.name, now) + attributes(now);
  if (row.folders)
    s += prefix(ZPF_TEXT("Folders")) + std::to_string(row.folders) + plus;
  if (row.files)
    s += prefix(ZPF_TEXT("Files")) + std::to_string(row.files) + plus;
  s += prefix(ZPF_TEXT("Size")) + zpf::size_text(row.size, t) + plus;
  s += modified(now);
  struct stat sub{};
  if (row.entries == 1 && S_ISDIR(now.st_mode)) {
    Fd inside(zpf::os::openat(folder, row.name.c_str(), kFolder));
    if (inside.n >= 0 && !zpf::os::fstatat(inside.n, row.sub.c_str(), &sub, AT_SYMLINK_NOFOLLOW)) {
      s += "\n----------------\n" + name(row.sub, sub) + attributes(sub);
      if (!S_ISDIR(sub.st_mode))
        s += prefix(ZPF_TEXT("Size")) + zpf::size_text(uint64_t(sub.st_size), t);
      s += modified(sub);
    }
  }
  return s;
}

bool valid_row(const ZpfScratchList *list, int64_t row) {
  return list && row >= 0 && row < int64_t(list->rows.size());
}

// The rows Delete takes: in the list's order, ".." left out. False for a row
// out of range.
bool chosen(const ZpfScratchList *list, const int64_t *rows, int64_t count, std::vector<size_t> &out) {
  out.clear();
  if (count < 0 || (count && !rows))
    return false;
  for (int64_t i = 0; i < count; ++i) {
    if (!valid_row(list, rows[i]))
      return false;
    if (!list->rows[size_t(rows[i])].parent)
      out.push_back(size_t(rows[i]));
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return true;
}

} // namespace

extern "C" int64_t zpf_scratch_list_open(const char *base, const char *leaf, const char *relative,
                                         int64_t column, int64_t descending, int64_t flags,
                                         ZpfScratchList **out, ZpfTextLookup lookup, void *user,
                                         char *message, int64_t mcap) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        if (!out || column < 0 || column >= ZPF_SCRATCH_COLUMNS)
          return ZPFM_ERR_INVALID_ARG;
        *out = nullptr;
        auto list = std::make_unique<ZpfScratchList>();
        list->base = base ? base : "";
        list->leaf = leaf ? leaf : "";
        list->column = column;
        list->descending = descending != 0;
        list->utc = (flags & ZPF_SCRATCH_LIST_UTC) != 0;
        if (!valid_name(list->leaf) || !split(relative, list->parts))
          return report({kErrno, EINVAL, list->base + "/" + list->leaf + "/" + (relative ? relative : "")}, t,
                        message, mcap);
        std::string resolved;
        Failure f;
        Fd baseFd = open_base(base, false, resolved, f);
        list->root = (resolved.empty() ? list->base : resolved) + "/" + list->leaf;
        struct stat st{};
        // A store that does not exist lists as empty.
        if (list->parts.empty() &&
            ((baseFd.n < 0 && f.reason == kErrno && f.error == ENOENT) ||
             (baseFd.n >= 0 && zpf::os::fstatat(baseFd.n, list->leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW) &&
              errno == ENOENT))) {
          *out = list.release();
          return ZPFM_OK;
        }
        if (baseFd.n < 0)
          return report(f, t, message, mcap);
        Fd store = private_folder(baseFd.n, list->leaf, false, list->root, f, &st);
        if (store.n < 0)
          return report(f, t, message, mcap);
        list->chain.push_back(st);
        const dev_t device = st.st_dev;
        Fd folder(::dup(store.n));
        if (folder.n < 0)
          return report({kErrno, errno, list->root}, t, message, mcap);
        bool session = false;
        for (size_t i = 0; i < list->parts.size(); ++i) {
          const std::string &part = list->parts[i];
          const std::string path = list->root + "/" + join(list->parts, i + 1);
          const bool known = (i == 0 && !part.compare(0, 8, "session-")) ||
                             (i == 1 && session && category_state(part) != ZPF_SCRATCH_STATE_UNKNOWN);
          Fd next;
          if (known)
            next = private_folder(folder.n, part, false, path, f, &st);
          else {
            next = Fd(zpf::open_folder(folder.n, part.c_str(), O_NOFOLLOW));
            if (next.n < 0) {
              const int error = errno;
              struct stat link{};
              f = (error == ELOOP || error == ENOTDIR || error == EMLINK) &&
                          !zpf::os::fstatat(folder.n, part.c_str(), &link, AT_SYMLINK_NOFOLLOW) &&
                          S_ISLNK(link.st_mode)
                      ? Failure{kLink, 0, path}
                      : Failure{kErrno, error, path};
            } else if (::fstat(next.n, &st)) {
              f = {kErrno, errno, path};
              next = Fd();
            }
          }
          if (next.n >= 0) {
            if (const Reason mount = mount_reason(folder.n, part.c_str(), st, device); mount != kErrno) {
              f = {mount, 0, path};
              next = Fd();
            }
          }
          if (next.n < 0)
            return report(f, t, message, mcap);
          if (i == 0) {
            session = known;
            list->level = known ? (::flock(next.n, LOCK_EX | LOCK_NB) ? ZPF_SCRATCH_STATE_ACTIVE
                                                                      : ZPF_SCRATCH_STATE_ENDED)
                                : ZPF_SCRATCH_STATE_UNKNOWN;
          } else if (i == 1 && list->level == ZPF_SCRATCH_STATE_ENDED)
            list->level = category_state(part);
          list->chain.push_back(st);
          folder = std::move(next);
        }
        std::vector<std::string> names;
        if (const int error = zpf::list_names(folder.n, names))
          return report(
              {kErrno, error,
               list->root + (list->parts.empty() ? "" : "/" + join(list->parts, list->parts.size()))},
              t, message, mcap);
        if ((flags & ZPF_SCRATCH_LIST_DOTS) && !list->parts.empty()) {
          ListRow up;
          up.name = "..";
          up.parent = up.folder = true;
          up.state = list->level;
          list->rows.push_back(std::move(up));
        }
        for (const auto &name : names) {
          ListRow row;
          row.name = name;
          row.order = list->rows.size();
          if (zpf::os::fstatat(folder.n, name.c_str(), &row.info, AT_SYMLINK_NOFOLLOW)) {
            if (errno == ENOENT)
              continue;
            end_on_out_of_memory(errno);
            row.state = ZPF_SCRATCH_STATE_UNSAFE;
            row.refusal = reason_text({kErrno, errno, {}}, t);
            list->rows.push_back(std::move(row));
            continue;
          }
          row.folder = S_ISDIR(row.info.st_mode);
          row.link = S_ISLNK(row.info.st_mode);
          if (list->parts.empty()) {
            if (!name.compare(0, 8, "session-"))
              probe_session(folder.n, list->root + "/" + name, list->chain[0], row, t);
            else
              row.state = ZPF_SCRATCH_STATE_UNKNOWN;
          } else if (list->parts.size() == 1 && list->level == ZPF_SCRATCH_STATE_ENDED) {
            row.state = category_state(name);
            if (row.state != ZPF_SCRATCH_STATE_UNKNOWN) {
              Failure why;
              struct stat content{};
              Fd sub = private_folder(folder.n, name, false, {}, why, &content);
              if (sub.n < 0) {
                end_on_out_of_memory(why);
                row.state = ZPF_SCRATCH_STATE_UNSAFE;
                row.refusal = reason_text(why, t);
              } else if (row.state != ZPF_SCRATCH_STATE_EXPORTS) {
                // Items that cannot be read are refused, as at the store's level.
                std::vector<std::string> items;
                if (const int error = zpf::list_names(sub.n, items)) {
                  row.state = ZPF_SCRATCH_STATE_UNSAFE;
                  row.refusal = reason_text({kErrno, error, {}}, t);
                } else {
                  row.kept = !items.empty();
                  row.recovery = row.kept && row.state == ZPF_SCRATCH_STATE_RECOVERY;
                }
              }
            }
          } else {
            row.state = list->level;
            row.kept = row.state == ZPF_SCRATCH_STATE_MAIL || row.state == ZPF_SCRATCH_STATE_RECOVERY;
            row.recovery = row.state == ZPF_SCRATCH_STATE_RECOVERY;
          }
          const Reason mount = row.folder ? mount_reason(folder.n, name.c_str(), row.info, device)
                               : row.info.st_dev != device ? kDevice
                                                           : kErrno;
          if (row.state != ZPF_SCRATCH_STATE_UNSAFE && mount != kErrno) {
            row.state = ZPF_SCRATCH_STATE_UNSAFE;
            row.refusal = reason_text({mount, 0, {}}, t);
          }
          if (row.refusal.empty() && protected_state(row.state))
            row.refusal = refusal(row.state, {}, t);
          if (row.folder && mount == kErrno)
            count(folder.n, name, device, row);
          else if (!row.folder)
            row.size = uint64_t(row.info.st_size);
          list->rows.push_back(std::move(row));
        }
        sort_rows(*list);
        *out = list.release();
        return ZPFM_OK;
      },
      message, mcap);
}

extern "C" void zpf_scratch_list_close(ZpfScratchList *list) {
  delete list;
}

extern "C" int64_t zpf_scratch_list_count(const ZpfScratchList *list) {
  return list ? int64_t(list->rows.size()) : 0;
}

extern "C" int64_t zpf_scratch_list_row(const ZpfScratchList *list, int64_t index) {
  if (!valid_row(list, index))
    return ZPFM_ERR_INVALID_ARG;
  const auto &row = list->rows[size_t(index)];
  return (row.folder && !row.link ? ZPF_SCRATCH_ROW_FOLDER : 0) | (row.link ? ZPF_SCRATCH_ROW_LINK : 0) |
         (row.parent ? ZPF_SCRATCH_ROW_PARENT : 0) | (!row.refusal.empty() ? ZPF_SCRATCH_ROW_PROTECTED : 0) |
         (row.kept ? ZPF_SCRATCH_ROW_KEPT : 0);
}

extern "C" int64_t zpf_scratch_list_state(const ZpfScratchList *list, int64_t index) {
  return valid_row(list, index) ? list->rows[size_t(index)].state : 0;
}

extern "C" int64_t zpf_scratch_list_cell(const ZpfScratchList *list, int64_t index, int64_t column,
                                         ZpfTextLookup lookup, void *user, char *text, int64_t cap) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        if (!valid_row(list, index) || column < 0 || column >= ZPF_SCRATCH_COLUMNS)
          return ZPFM_ERR_INVALID_ARG;
        const auto &row = list->rows[size_t(index)];
        std::string s;
        const std::string plus = row.interrupted ? "+" : "";
        if (row.parent)
          s = column == ZPF_SCRATCH_COL_NAME ? row.name : std::string();
        else
          switch (column) {
          case ZPF_SCRATCH_COL_NAME:
            s = row.name;
            break;
          case ZPF_SCRATCH_COL_MODIFIED:
            s = zpf::time_text(ticks(row.info), 0, 0, kTimestampPrintLevel_MIN, list->utc);
            break;
          case ZPF_SCRATCH_COL_SIZE:
            s = browse_size(row.size) + plus;
            break;
          case ZPF_SCRATCH_COL_FILES:
            s = row.link ? t(ZPF_TEXT("Link")) : row.files ? std::to_string(row.files) + plus : std::string();
            break;
          case ZPF_SCRATCH_COL_FOLDERS:
            s = row.folders ? std::to_string(row.folders) + plus : std::string();
            break;
          case ZPF_SCRATCH_COL_NAME2:
            s = row.entries == 1 ? row.sub : std::string();
            break;
          case ZPF_SCRATCH_COL_STATE:
            s = state_words(row.state, t);
            break;
          }
        return zpf::copyText(s, text, cap);
      },
      nullptr, 0);
}

extern "C" int64_t zpf_scratch_list_header(int64_t column, ZpfTextLookup lookup, void *user, char *text,
                                           int64_t cap) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        static const char *const words[] = {ZPF_TEXT("Name"),  ZPF_TEXT("Modified"), ZPF_TEXT("Size"),
                                            ZPF_TEXT("Files"), ZPF_TEXT("Folders"),  ZPF_TEXT("Name"),
                                            ZPF_TEXT("State")};
        if (column < 0 || column >= ZPF_SCRATCH_COLUMNS)
          return ZPFM_ERR_INVALID_ARG;
        // Upstream's Name-2: the name's header and "-2".
        return zpf::copyText(t(words[column]) + (column == ZPF_SCRATCH_COL_NAME2 ? "-2" : ""), text, cap);
      },
      nullptr, 0);
}

extern "C" int64_t zpf_scratch_list_sort_next(int64_t column, int64_t descending, int64_t clicked) {
  if (clicked == column)
    return descending ? 0 : 1;
  return clicked == ZPF_SCRATCH_COL_NAME || clicked == ZPF_SCRATCH_COL_NAME2 ? 0 : 1;
}

extern "C" int64_t zpf_scratch_list_focus(const ZpfScratchList *list, const char *const *select,
                                          int64_t count, const char *focus, int64_t *rows, int64_t *focused) {
  return guarded(
      [&]() -> int64_t {
        if (!list || count < 0 || (count && !select) || !focused || (!rows && !list->rows.empty()))
          return ZPFM_ERR_INVALID_ARG;
        std::set<std::string> named;
        for (int64_t i = 0; i < count; ++i) {
          if (!select[i])
            return ZPFM_ERR_INVALID_ARG;
          named.insert(select[i]);
        }
        int64_t selected = 0, at = -1;
        for (size_t i = 0; i < list->rows.size(); ++i) {
          const std::string &name = list->rows[i].name;
          if (named.count(name))
            rows[selected++] = int64_t(i);
          if (at < 0 && focus && *focus && name == focus)
            at = int64_t(i);
        }
        // As upstream's: with nothing focused the first row is, and
        // selected when nothing was to be.
        if (at < 0 && !list->rows.empty()) {
          at = 0;
          if (!count)
            rows[selected++] = 0;
        }
        *focused = at;
        return selected;
      },
      nullptr, 0);
}

extern "C" int64_t zpf_scratch_list_text(const ZpfScratchList *list, int64_t what, ZpfTextLookup lookup,
                                         void *user, char *text, int64_t cap) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        std::string s;
        if (what == ZPF_SCRATCH_TEXT_TITLE)
          s = t(ZPF_TEXT("Delete Temporary Files"));
        else if (what == ZPF_SCRATCH_TEXT_FILTER)
          s = t(ZPF_TEXT("7zpfm temporary files"));
        else if (what == ZPF_SCRATCH_TEXT_LINK)
          // ZPF: upstream spells it "link openning was blocked by 7-Zip".
          s = t(ZPF_TEXT("Link opening was blocked by 7-Zip."));
        else if (what == ZPF_SCRATCH_TEXT_DELETE)
          s = t(ZPF_TEXT("Delete"));
        else if (!list)
          return ZPFM_ERR_INVALID_ARG;
        else if (what == ZPF_SCRATCH_TEXT_FOLDER) {
          const std::string here = join(list->parts, list->parts.size());
          s = list->root + (here.empty() ? "" : "/" + here) + "/";
        } else if (what == ZPF_SCRATCH_TEXT_RELATIVE)
          s = join(list->parts, list->parts.size());
        else if (what == ZPF_SCRATCH_TEXT_PARENT)
          s = list->parts.empty() ? std::string() : join(list->parts, list->parts.size() - 1);
        else if (what == ZPF_SCRATCH_TEXT_LEFT)
          s = list->parts.empty() ? std::string() : list->parts.back();
        else if (what == ZPF_SCRATCH_TEXT_FAILURE)
          s = list->failure;
        else
          return ZPFM_ERR_INVALID_ARG;
        return zpf::copyText(s, text, cap);
      },
      nullptr, 0);
}

extern "C" int64_t zpf_scratch_list_path(const ZpfScratchList *list, int64_t index, int64_t full, char *text,
                                         int64_t cap) {
  return guarded(
      [&]() -> int64_t {
        if (!valid_row(list, index) || list->rows[size_t(index)].parent)
          return ZPFM_ERR_INVALID_ARG;
        const std::string here = join(list->parts, list->parts.size());
        const std::string &name = list->rows[size_t(index)].name;
        return zpf::copyText(full ? list->path(size_t(index)) : (here.empty() ? name : here + "/" + name),
                             text, cap);
      },
      nullptr, 0);
}

extern "C" int64_t zpf_scratch_list_properties(ZpfScratchList *list, int64_t index, ZpfTextLookup lookup,
                                               void *user, char *text, int64_t cap) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        if (!list)
          return ZPFM_ERR_INVALID_ARG;
        list->failure.clear();
        if (!valid_row(list, index) || list->rows[size_t(index)].parent)
          return ZPFM_ERR_INVALID_ARG;
        Fd store, folder;
        Failure f;
        const std::string path = list->path(size_t(index));
        std::string s;
        if (reopen(*list, store, folder, nullptr, f))
          s = properties(folder.n, list->rows[size_t(index)], list->chain[0].st_dev, t, list->utc, f, path);
        if (s.empty()) {
          list->failure = failure_text(f, t);
          return result(f);
        }
        return zpf::copyText(s, text, cap);
      },
      nullptr, 0);
}

extern "C" int64_t zpf_scratch_list_check(ZpfScratchList *list, const int64_t *rows, int64_t count) {
  return guarded(
      [&]() -> int64_t {
        if (!list)
          return ZPFM_ERR_INVALID_ARG;
        list->failure.clear();
        std::vector<size_t> picked;
        if (!chosen(list, rows, count, picked))
          return ZPFM_ERR_INVALID_ARG;
        bool kept = false;
        for (const size_t i : picked) {
          const auto &row = list->rows[i];
          if (!row.refusal.empty()) {
            list->failure = row.refusal + " : " + list->path(i);
            return ZPFM_ERR_ACCESS;
          }
          kept = kept || row.kept;
        }
        return picked.empty() ? 0 : kept ? ZPF_SCRATCH_ASK_KEPT : ZPF_SCRATCH_ASK;
      },
      nullptr, 0);
}

extern "C" int64_t zpf_scratch_list_question(ZpfScratchList *list, const int64_t *rows, int64_t count,
                                             int64_t part, ZpfTextLookup lookup, void *user, char *text,
                                             int64_t cap) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        if (!list || part < 0 || part > 2)
          return ZPFM_ERR_INVALID_ARG;
        list->failure.clear();
        std::vector<size_t> picked;
        if (!chosen(list, rows, count, picked) || picked.empty())
          return ZPFM_ERR_INVALID_ARG;
        const auto &first = list->rows[picked[0]];
        const auto question = [&](int64_t which) {
          std::string s;
          const int64_t n = zpf_delete_question_text(0, int64_t(picked.size()), first.name.c_str(),
                                                     first.folder ? 1 : 0, which, lookup, user, nullptr, 0);
          s.resize(size_t(std::max<int64_t>(n, 1)));
          // Out of memory is the only way upstream's words can fail here.
          if (n < 1 || zpf_delete_question_text(0, int64_t(picked.size()), first.name.c_str(),
                                                first.folder ? 1 : 0, which, lookup, user, &s[0], n) != n)
            throw std::bad_alloc();
          s.resize(size_t(n) - 1);
          return s;
        };
        std::string s;
        if (part == 0)
          s = question(0);
        else if (part == 2) {
          s = t(ZPF_TEXT(
              "Delete the mail attachments and recovery files of sessions that have ended? A mail message still being written may need its attachment."));
          if (std::any_of(picked.begin(), picked.end(), [&](size_t i) { return list->rows[i].recovery; }))
            s += "\n" + t(ZPF_TEXT("Recovery files may hold edits that were saved nowhere else."));
        } else if (picked.size() == 1) {
          // The item's properties, read again; one that has gone is said,
          // and nothing is asked: its list read again under the question,
          // ZPF: upstream asks about one item and deletes another
          Fd store, folder;
          Failure f;
          const std::string path = list->path(picked[0]);
          std::string props;
          if (reopen(*list, store, folder, nullptr, f))
            props = properties(folder.n, first, list->chain[0].st_dev, t, list->utc, f, path);
          if (props.empty()) {
            list->failure = failure_text(f, t);
            return result(f);
          }
          s = question(1) + "\n\n" + props;
        } else {
          s = question(1) + "\n\n";
          for (size_t k = 0; k < picked.size(); ++k) {
            if (k >= 10) {
              s += "...";
              break;
            }
            const auto &row = list->rows[picked[k]];
            s += row.name + (row.folder ? "/" : "") + "\n";
          }
        }
        return zpf::copyText(s, text, cap);
      },
      nullptr, 0);
}

extern "C" int64_t zpf_scratch_list_delete(ZpfScratchList *list, const int64_t *rows, int64_t count,
                                           ZpfTextLookup lookup, void *user) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        if (!list)
          return ZPFM_ERR_INVALID_ARG;
        list->failure.clear();
        std::vector<size_t> picked;
        if (!chosen(list, rows, count, picked))
          return ZPFM_ERR_INVALID_ARG;
        if (picked.empty())
          return ZPFM_OK;
        for (const size_t i : picked)
          if (!list->rows[i].refusal.empty()) {
            list->failure = list->rows[i].refusal + " : " + list->path(i);
            return ZPFM_ERR_ACCESS;
          }
        Fd store, folder, lease;
        Failure f;
        if (!reopen(*list, store, folder, &lease, f)) {
          list->failure = failure_text(f, t);
          return result(f);
        }
        // As upstream's: in order, stopping at the first that fails.
        for (const size_t i : picked)
          if (!remove_row(*list, folder.n, list->rows[i], list->path(i), f)) {
            list->failure = failure_text(f, t);
            return result(f);
          }
        return ZPFM_OK;
      },
      nullptr, 0);
}
