// Navigation policy shared by both frontends (port/abi/navigation/zpfm_navigation.h).
#include "../os/os_edge.hpp"
#include "../../abi/display/zpfm_display.h"
#include "../../abi/navigation/zpfm_navigation.h"
#include "../../abi/places/zpfm_places.h"
#include "../../abi/archive/zpfm_open.h"
#include "../../abi/archive/zpfm_operation_read.h"
#include "../../abi/archive/zpfm_password_retry.h"
#include "../../abi/flat/zpfm_flat.h"
#include "../../abi/launch/zpfm_open_safety.h"
#include "../ops/archive_identity.hpp"
#include "../ops/archive_names.hpp"
#include "../os/linux_paths.hpp"
#include "../os/system_result.hpp"
#include "text.hpp"
#include "zpfm_kv.hpp"
#include "../os/volumes_zpfm.h"
#include "../ops/exception_barrier.hpp"

#include <cerrno>
#include <cstdio>
#include <algorithm>
#include <cstring>
#include <memory>
#include <sys/stat.h>
#include <new>
#include <string>
#include <vector>

// Flat View of a folder on disk just opened, below its own rows (folder_zpfm.cpp).
extern "C" int64_t zpf_flat_reached(ZpfmFolder *folder, int64_t (*cancel)(void *), void *opaque);

extern "C" int64_t zpf_navigation_abi_version(void) {
  return ZPF_NAVIGATION_ABI_VERSION;
}

extern "C" int64_t zpf_navigation_absolute(const char *base, const char *path, char *out, int64_t capacity) {
  if (!base || base[0] != '/' || !path || !*path || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry(
      [&]() -> int64_t { return zpf::copyText(zpf::absolute_path(base, path), out, capacity); });
}

// Upstream's FM.cpp after a failed start: E_ABORT exits silently; a file that
// did not open as an archive (S_FALSE) names it, as an encrypted one when it
// asked for a password; any other error shows its own text.
extern "C" int64_t zpf_navigation_failure(int64_t result, int64_t password_prompts) {
  const bool asked = password_prompts > 0;
  switch (result) {
  case ZPFM_ERR_ABORTED:
    return ZPF_NAVIGATION_FAILURE_SILENT;
  case ZPFM_ERR_NO_FORMAT:
  case ZPFM_ERR_DATA:
  case ZPFM_ERR_CRC:
  case ZPFM_ERR_WRONG_PASSWORD:
  case ZPFM_ERR_UNEXPECTED_END:
  case ZPFM_ERR_UNSUPPORTED_METHOD:
    return asked || result == ZPFM_ERR_WRONG_PASSWORD ? ZPF_NAVIGATION_FAILURE_ENCRYPTED
                                                      : ZPF_NAVIGATION_FAILURE_NOT_ARCHIVE;
  default:
    return ZPF_NAVIGATION_FAILURE_ERROR;
  }
}

// "Cannot open %1: %2", in t's words, as the panels say it
// (zpf_frontend_text).
static std::string cannotOpen(const zpf::Text &t, const std::string &path, const std::string &reason) {
  return zpf::frontend_text(ZPF_FRONTEND_TEXT_OPEN, path.c_str(), reason.c_str(), t);
}

// Upstream's "{0}" filled with path.
static std::string named(const zpf::Text &t, const char *source, const std::string &path) {
  std::string text = t(source);
  const size_t at = text.find("{0}");
  if (at != std::string::npos)
    text.replace(at, 3, path);
  return text;
}

extern "C" int64_t zpf_navigation_failure_text(int64_t result, int64_t password_prompts, const char *path,
                                               const char *open_errors, ZpfTextLookup lookup, void *user,
                                               char *out, int64_t capacity) {
  if (!path || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::string text;
    // An earlier build's place route names no path (path()).
    if (result == ZPFM_ERR_NOT_SUPPORTED && std::strncmp(path, "zpfm:place:", 11) == 0)
      return zpf::copyText(text, out, capacity);
    switch (zpf_navigation_failure(result, password_prompts)) {
    case ZPF_NAVIGATION_FAILURE_SILENT:
      return zpf::copyText(text, out, capacity);
    case ZPF_NAVIGATION_FAILURE_NOT_ARCHIVE:
      text = named(t, ZPF_TEXT("Cannot open file '{0}' as archive"), path);
      break;
    case ZPF_NAVIGATION_FAILURE_ENCRYPTED:
      text = named(t, ZPF_TEXT("Cannot open encrypted archive '{0}'. Wrong password?"), path);
      break;
    default:
      text = cannotOpen(t, path, t(zpfm_strerror(result)));
    }
    if (open_errors && *open_errors)
      text += std::string("\n") + open_errors;
    return zpf::copyText(text, out, capacity);
  });
}

extern "C" int64_t zpf_open_failure_text(int64_t steps, int64_t mode, int64_t result, const char *path,
                                         const char *detail, ZpfTextLookup lookup, void *user, char *out,
                                         int64_t capacity) {
  if (!path || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::string text;
    // ZPF: upstream says an Open Inside failure twice. Said once.
    switch (zpf_open_next(steps, mode, result)) {
    case ZPF_OPEN_NEXT_SILENT:
    case ZPF_OPEN_NEXT_EXTERNAL:
      break;
    case ZPF_OPEN_NEXT_WRONG_PASSWORD:
      text = named(t, ZPF_TEXT("Cannot open encrypted archive '{0}'. Wrong password?"), path);
      break;
    default: {
      std::string reason = t(zpfm_strerror(result));
      if (detail && *detail)
        reason += ": " + std::string(detail);
      text = cannotOpen(t, path, reason);
    }
    }
    return zpf::copyText(text, out, capacity);
  });
}

// ------------------------------------------------------------ saved folders

namespace {
bool panelKey(int64_t panel, char (&key)[32]) {
  if (panel < 0 || panel > 1)
    return false;
  std::snprintf(key, sizeof key, "FM/PanelPath%d", int(panel));
  return true;
}
} // namespace

extern "C" int64_t zpf_panel_path_load(ZpfExtractSettingsGet get, int64_t panel, char *out,
                                       int64_t capacity) {
  return zpf::entry([&]() -> int64_t {
    char key[32];
    if (!get || !panelKey(panel, key) || capacity < 0 || (!out && capacity))
      return ZPFM_ERR_INVALID_ARG;
    try {
      std::vector<char> text(256);
      for (;;) {
        ZpfmSetting value{};
        const int64_t r = get(key, ZPFM_SETTING_STRING, &value, text.data(), int64_t(text.size()));
        if (r > 0 && size_t(r) > text.size()) {
          text.resize(size_t(r));
          continue;
        }
        if (r)
          return r > 0 ? ZPFM_ERR_INTERNAL : r;
        // Nothing saved reads as upstream's empty path.
        if (!value.text || !*value.text)
          return ZPFM_ERR_NOT_FOUND;
        return zpf::copyText(std::string(value.text), out, capacity);
      }
    } catch (const std::bad_alloc &) {
      return ZPFM_ERR_NO_MEM;
    }
  });
}

extern "C" int64_t zpf_panel_path_save(ZpfExtractSettingsSet set, int64_t panel, const char *path) {
  char key[32];
  if (!set || !path || !panelKey(panel, key))
    return ZPFM_ERR_INVALID_ARG;
  ZpfmSetting value{};
  value.text = path;
  return set(key, ZPFM_SETTING_STRING, &value);
}

// ---------------------------------------------------------------- route
//
// A route is upstream's CPanel::_parentFolders with the folder shown: each
// archive level keeps the identity of its view (the folder shown in it, or
// the folder the next level was entered from), from which every name shown is
// derived: the outer file's path, then each level's directory and the member
// the next level was entered as, unescaped.

#include "../ops/zpf_folder.h"
#include "../../../vendor/7zip/CPP/7zip/PropID.h"

struct ZpfRoute {
  struct Level {
    std::shared_ptr<ZpfOperationIdentity> view;
    bool held = false;    // the panel holds this nested level
    bool discard = false; // asked about (zpf_route_leave): the user declined to update its changed copy
    bool stale = false;   // a level below was written into it: open it again from its source
  };
  bool shown = false;
  std::string path;  // outside archives: ZPFM_PATH_VOLUMES or a folder on disk
  bool flat = false; // outside archives: shown in Flat View
  std::vector<Level> levels;
  // The panel holding the route (zpf_route_visit): hidden, and whether a
  // folder of the route was kept in Folders History or shown since.
  bool hidden = false;
  bool kept = false;
};

namespace {
using IdentityRef = std::shared_ptr<ZpfOperationIdentity>;
// Archives opened inside each other that one route holds at most.
constexpr size_t kMaxLevels = 128;

// An identity as the route shows it in a path (archiveShownPath): each name's
// '/' as '_', as upstream's address shows a folder.
std::string shownName(const std::string &identity) {
  return identity.empty() ? identity : zpf::archiveShownPath(identity);
}
std::string joined(const std::string &folder, const std::string &name) {
  if (name.empty())
    return folder;
  return folder == "/" ? "/" + name : folder + "/" + name;
}
std::string lastPart(const std::string &path) {
  const auto slash = path.rfind('/');
  return slash == std::string::npos ? path : path.substr(slash + 1);
}
std::string withoutLastPart(const std::string &path) {
  const auto slash = path.rfind('/');
  return slash == std::string::npos ? std::string() : path.substr(0, slash);
}
bool diskParent(const std::string &path, std::string &parent) {
  if (path.empty() || path == ZPFM_PATH_VOLUMES)
    return false;
  if (path == "/") {
    parent = ZPFM_PATH_VOLUMES;
    return true;
  }
  const auto slash = path.rfind('/');
  parent = slash == 0 || slash == std::string::npos ? "/" : path.substr(0, slash);
  return true;
}

std::string levelFolder(const ZpfRoute &route, size_t index);
// The PATH of a level's archive: the file, or the folder above and the member.
std::string levelArchive(const ZpfRoute &route, size_t index) {
  const auto &view = *route.levels[index].view;
  if (index == 0)
    return view.source.path;
  return joined(levelFolder(route, index - 1), shownName(view.member));
}
std::string levelFolder(const ZpfRoute &route, size_t index) {
  return joined(levelArchive(route, index), shownName(route.levels[index].view->directory));
}
std::string routePath(const ZpfRoute &route) {
  return route.levels.empty() ? route.path : levelFolder(route, route.levels.size() - 1);
}

// Where Up goes, and the NAME it focuses there (upstream's OpenParentFolder).
bool routeParent(const ZpfRoute &route, std::string &path, std::string &focus) {
  focus.clear();
  if (route.levels.empty()) {
    if (!diskParent(route.path, path))
      return false;
    if (route.path != "/")
      focus = lastPart(route.path);
    return true;
  }
  const size_t last = route.levels.size() - 1;
  const auto &view = *route.levels[last].view;
  if (!view.directory.empty()) {
    path = joined(levelArchive(route, last), shownName(withoutLastPart(view.directory)));
    focus = lastPart(view.directory);
    return true;
  }
  if (last > 0) {
    path = levelFolder(route, last - 1);
    focus = view.member;
    return true;
  }
  diskParent(view.source.path, path);
  focus = lastPart(view.source.path);
  return true;
}

// Whether path is folder or below it.
bool holds(const std::string &folder, const std::string &path) {
  return path == folder || (path.size() > folder.size() && path.compare(0, folder.size(), folder) == 0 &&
                            (folder == "/" || path[folder.size()] == '/'));
}
// The innermost level whose archive holds path, or -1.
int64_t levelHolding(const ZpfRoute &route, const std::string &path) {
  for (size_t i = route.levels.size(); i-- > 0;)
    if (holds(levelArchive(route, i), path))
      return (int64_t)i;
  return -1;
}

bool requestValid(const ZpfRouteRequest *request) {
  if (!request || request->struct_size != sizeof(ZpfRouteRequest) ||
      (request->flat != 0 && request->flat != 1) ||
      (request->flat_archive != 0 && request->flat_archive != 1) ||
      (request->folder != 0 && request->folder != 1))
    return false;
  switch (request->kind) {
  case ZPF_ROUTE_GO_PATH:
    return request->text &&
           (request->reach == ZPF_NAVIGATION_NEAREST || request->reach == ZPF_NAVIGATION_START ||
            request->reach == ZPF_NAVIGATION_EXACT);
  case ZPF_ROUTE_GO_CHILD:
    return request->text && *request->text;
  case ZPF_ROUTE_GO_PARENT:
  case ZPF_ROUTE_GO_REFRESH:
    return true;
  default:
    return false;
  }
}
// A typed path without its trailing separators ("/" stays).
std::string trimmedPath(const char *text) {
  std::string path(text);
  while (path.size() > 1 && path.back() == '/')
    path.pop_back();
  return path;
}
// Whether an open of target shows the top: Volumes by its own word, or text
// that is no absolute path opened as the nearest folder, as upstream's
// BindToPath binds it in the root folder. A route an earlier build saved
// among the places is no path: its open is refused.
bool opensTop(const std::string &target, int64_t reach) {
  return target == ZPFM_PATH_VOLUMES ||
         ((target.empty() || target[0] != '/') && reach == ZPF_NAVIGATION_NEAREST &&
          target.compare(0, 11, "zpfm:place:") != 0);
}

// An absolute path typed with "." or ".." parts, as upstream's BindToPath
// takes it from the disk: the longest leading part whose full path the system
// finds, Windows taking "." and ".." by name there (FindFirstFileW,
// GetFullPathAndSplit); what follows it, below an archive's file, is bound by
// name and stops at the first "." or "..", which names no member. Empty parts
// after the part found stay (an archive's branch of names stored with a
// leading '/').
std::string boundOnDisk(const std::string &target) {
  std::vector<std::string> parts;
  for (size_t at = 1; at <= target.size();) {
    size_t end = target.find('/', at);
    if (end == std::string::npos)
      end = target.size();
    parts.push_back(target.substr(at, end - at));
    at = end + 1;
  }
  const auto dots = [](const std::string &part) {
    return part == "." || part == "..";
  };
  if (std::none_of(parts.begin(), parts.end(), dots))
    return target;
  for (size_t found = parts.size(); found > 0; --found) {
    if (parts[found - 1].empty())
      continue;
    std::string prefix;
    for (size_t i = 0; i < found; ++i)
      prefix += "/" + parts[i];
    const std::string full = zpf::absolute_path("/", prefix);
    struct stat st{};
    if (zpf::os::lstat(full.c_str(), &st) != 0)
      continue;
    std::string path = full == "/" ? "" : full;
    for (size_t i = found; i < parts.size() && !dots(parts[i]); ++i)
      path += "/" + parts[i];
    return path.empty() ? "/" : path;
  }
  return zpf::absolute_path("/", target);
}

int64_t captured(ZpfmFolder *folder, IdentityRef &out) {
  ZpfOperationIdentity *identity = nullptr;
  const int64_t r = zpf_operation_identity_capture(folder, &identity);
  if (r != ZPFM_OK)
    return r;
  out.reset(identity);
  return ZPFM_OK;
}

// One open of a request, run by zpf_password_run.
struct RouteOpen {
  const ZpfRoute *current;
  ZpfmCtx *ctx;
  const ZpfRouteRequest *request;
  const ZpfmReadCallbacks *cb = nullptr;
  bool entered = false; // a nested level was entered: it asked its own passwords
  // The folder open now. Each open puts its folder here (slot), so that a
  // failure or an exception after it closes the folder; the caller takes it
  // only once the route is made (zpf_route_open).
  ZpfmFolder *folder = nullptr;
  std::unique_ptr<ZpfRoute> reached;

  ~RouteOpen() { close(); }
  void close() {
    if (folder)
      zpfm_folder_close(ctx, folder);
    folder = nullptr;
    reached.reset();
  }
  // Where the next open puts its folder: the one open before it is closed.
  ZpfmFolder **slot() {
    close();
    return &folder;
  }
  // Flat View for folders on disk and for archives (upstream's
  // _flatModeForDisk and _flatModeForArc): each archive level is shown with
  // the archive one.
  bool flat() const { return request->flat != 0; }
  bool flatArchive() const { return request->flat_archive != 0; }
  static int64_t cancelled(void *opaque) {
    const auto *read = static_cast<const ZpfmReadCallbacks *>(opaque);
    return read && read->progress && read->progress(read->user, -1, -1, -1, -1) ? 1 : 0;
  }

  // folder, on disk or Volumes, was reached: shown flat when asked, unless it
  // could not be listed.
  int64_t onDisk() {
    reached.reset(new ZpfRoute);
    reached->shown = true;
    reached->path = folder->Path.Ptr();
    if (!flat() || folder->Provider != ZPFM_PROVIDER_FS)
      return ZPFM_OK;
    // A folder that can no longer be listed shows empty; the panel stays in
    // Flat View for when it can be.
    reached->flat = true;
    if (zpf_navigation_unlisted(folder))
      return ZPFM_OK;
    // Listed below the folder's own rows, which the open listed.
    return zpf_flat_reached(folder, cancelled, const_cast<ZpfmReadCallbacks *>(cb));
  }
  // levels kept, and the innermost level's view open as folder.
  int64_t inArchive(std::vector<ZpfRoute::Level> levels) {
    reached.reset(new ZpfRoute);
    reached->shown = true;
    reached->levels = std::move(levels);
    for (auto &level : reached->levels)
      level.held = level.discard = level.stale = false;
    return ZPFM_OK;
  }
  // Whatever was reached as folder: on disk, or an archive opened from the
  // disk.
  int64_t reachedFromDisk() {
    if (folder->Provider == ZPFM_PROVIDER_FS || folder->Provider == ZPFM_PROVIDER_VOLUMES)
      return onDisk();
    return levelFromDisk();
  }
  // An archive opened from the disk, as folder, is the route's outer level.
  int64_t levelFromDisk() {
    IdentityRef view;
    int64_t r = captured(folder, view);
    if (r == ZPFM_OK && flatArchive() && !view->flat) {
      r = zpf_operation_identity_view(view.get(), ctx, "", 1, cb, slot());
      if (r == ZPFM_OK)
        r = captured(folder, view);
    }
    if (r != ZPFM_OK)
      return r;
    ZpfRoute::Level level;
    level.view = std::move(view);
    return inArchive({level});
  }
  // A view of an identity, as folder: directory below it, flat or not; its
  // new identity.
  int64_t view(const ZpfOperationIdentity &from, const std::string &directory, bool asFlat,
               IdentityRef &out) {
    const int64_t r = zpf_operation_identity_view(&from, ctx, directory.c_str(), asFlat ? 1 : 0, cb, slot());
    return r == ZPFM_OK ? captured(folder, out) : r;
  }
  // Each of the first count levels from its source, opened once each: the
  // outer file at its folder, then each nested level from its copy as it now
  // is, or, when its copy holds no change and the level above changed or was
  // entered again, entered again from it. A changed copy is never replaced by
  // the member above it. The last level is opened at the folder it showed,
  // or, atRoot, at its root: that folder may have gone since. folder is the
  // last view.
  int64_t reopened(std::vector<ZpfRoute::Level> &levels, size_t count, bool lastFlat, bool atRoot) {
    IdentityRef above;
    bool replaced = false; // a level above was entered again
    for (size_t i = 0; i < count; ++i) {
      const ZpfOperationIdentity &old = *levels[i].view;
      const bool last = i + 1 == count;
      const bool asFlat = last ? lastFlat : old.flat;
      const std::string directory = last && atRoot ? std::string() : old.directory;
      IdentityRef now;
      int64_t r;
      if (i == 0) {
        const std::string at = old.source.path + (directory.empty() ? std::string() : "/" + directory);
        // With the password the level keeps, which its new view keeps too.
        r = zpf_folder_open_level(ctx, at.c_str(), old.format.c_str(), cb, old.password, slot());
        if (r == ZPFM_OK && asFlat)
          r = zpf_folder_flat_in_place(folder);
        if (r == ZPFM_OK)
          r = captured(folder, now);
      } else {
        ZpfOperationIdentity *level = nullptr;
        const bool modified = zpf_operation_identity_modified(&old) == ZPFM_TRUE;
        r = replaced ? ZPFM_ERR_CHANGED : zpf_operation_identity_current(&old, &level);
        bool again = false;
        if (r == ZPFM_ERR_CHANGED && !modified) {
          entered = replaced = again = true;
          // Entered again: that open is the level's view.
          r = zpf_operation_read_enter_view(above.get(), old.member.c_str(), old.format.c_str(), cb, ctx,
                                            directory.c_str(), asFlat ? 1 : 0, slot(), &level);
        }
        std::unique_ptr<ZpfOperationIdentity> nested(level);
        if (r == ZPFM_OK)
          r = again ? captured(folder, now) : view(*nested, directory, asFlat, now);
      }
      if (r != ZPFM_OK)
        return r;
      levels[i].view = now;
      above = now;
    }
    return ZPFM_OK;
  }
  // The levels kept from the current route, opened again from their sources
  // when a level below was written into them, or their archive changed since
  // (a change made from another panel): a listing shows the archive as it is.
  // atRoot: the last one is then opened at its root, whatever became of the
  // folder it showed, for a request that binds its own folder from there
  // (folderBelow); otherwise at that folder, for a request below it. Out of
  // memory examining a level ends the request: it is never taken for a
  // change, and the levels opened again.
  int64_t kept(size_t count, std::vector<ZpfRoute::Level> &levels, bool atRoot) {
    levels.assign(current->levels.begin(), current->levels.begin() + (std::ptrdiff_t)count);
    bool stale = false;
    for (const auto &level : levels) {
      const int64_t now = level.stale ? ZPFM_ERR_CHANGED : zpf_operation_identity_check(level.view.get());
      if (now == ZPFM_ERR_NO_MEM)
        return now;
      stale = now != ZPFM_OK;
      if (stale)
        break;
    }
    if (!stale)
      return ZPFM_OK;
    return reopened(levels, count, !atRoot && levels.back().view->flat, atRoot);
  }
  // The deepest folder of directory that opens below a level's root, in one
  // open of the archive, or directory itself when exact; as folder.
  int64_t folderBelow(const ZpfOperationIdentity &at, std::string directory, bool exact, IdentityRef &out) {
    ZpfOperationIdentity *now = nullptr;
    int64_t r = zpf_operation_identity_current(&at, &now);
    std::unique_ptr<ZpfOperationIdentity> root(now);
    if (r != ZPFM_OK)
      return r;
    if (exact)
      return view(*root, directory, flatArchive(), out);
    for (;;) {
      r = zpf_operation_identity_view_below(root.get(), ctx, directory.c_str(), flatArchive() ? 1 : 0, cb,
                                            slot());
      if (r == ZPFM_OK)
        r = captured(folder, out);
      // A directory the view refuses before it opens anything (a component
      // the identity syntax cannot name): the folder above it.
      if (r != ZPFM_ERR_INVALID_ARG || directory.empty())
        return r;
      directory = withoutLastPart(directory);
    }
  }

  int64_t path() {
    const std::string target = trimmedPath(request->text);
    // A route an earlier build saved among the places is no path.
    if (target.compare(0, 11, "zpfm:place:") == 0)
      return ZPFM_ERR_NOT_SUPPORTED;
    // Text that is no absolute path, opened as the nearest folder, leaves the
    // top shown, as upstream's BindToPath binds it in the root folder: here
    // Volumes (its own word typed back among it).
    if (opensTop(target, request->reach)) {
      const int64_t r = zpfm_folder_open_with_callbacks(ctx, ZPFM_PATH_VOLUMES, cb, slot());
      return r == ZPFM_OK ? onDisk() : r;
    }
    if (target.empty() || target[0] != '/') {
      // Refused by the open, with its reason ("path must be absolute...").
      const int64_t r = zpf_navigation_open(ctx, target.c_str(), request->reach, cb, slot());
      return r == ZPFM_OK ? ZPFM_ERR_INVALID_ARG : r;
    }
    if (request->format && *request->format) {
      // A file on disk opened with a type, exactly.
      const int64_t r = zpf_open_format(ctx, target.c_str(), request->format, cb, slot());
      return r == ZPFM_OK ? levelFromDisk() : r;
    }
    const int64_t holding = current && current->shown ? levelHolding(*current, target) : -1;
    if (holding >= 0) {
      std::vector<ZpfRoute::Level> levels;
      int64_t r = kept((size_t)holding + 1, levels, true);
      if (r != ZPFM_OK)
        return r;
      const std::string archive = levelArchive(*current, (size_t)holding);
      const std::string rest = target.size() > archive.size() ? target.substr(archive.size() + 1) : "";
      // The branch of names stored with a leading '/' shows as "/" below the
      // archive ("a.tar//"), which the trimmed target lost.
      const std::string given(request->text);
      const bool branch = rest.empty() && given.size() >= archive.size() + 2 &&
                          given.compare(0, archive.size(), archive) == 0 &&
                          given.find_first_not_of('/', archive.size()) == std::string::npos;
      IdentityRef now;
      r = folderBelow(*levels.back().view,
                      branch         ? zpf::archiveComponent("")
                      : rest.empty() ? std::string()
                                     : zpf::archivePathIdentity(rest),
                      request->reach == ZPF_NAVIGATION_EXACT, now);
      if (r != ZPFM_OK)
        return r;
      levels.back().view = now;
      return inArchive(std::move(levels));
    }
    // From the disk the open takes the branch below an archive's file
    // ("a.tar//"), which the trimmed target lost; below a folder it is the
    // folder. "." and ".." are taken as upstream takes them there.
    const bool branch = target != "/" && std::string(request->text).size() >= target.size() + 2;
    const std::string bound = boundOnDisk(target);
    const std::string disk = branch && bound != "/" ? bound + "//" : bound;
    const int64_t r = zpf_navigation_open(ctx, disk.c_str(), request->reach, cb, slot());
    return r == ZPFM_OK ? reachedFromDisk() : r;
  }

  int64_t child() {
    if (!current || !current->shown)
      return ZPFM_ERR_INVALID_ARG;
    const std::string name = request->text;
    const std::string format = request->format ? request->format : "";
    if (current->levels.empty()) {
      int64_t r;
      if (current->path == ZPFM_PATH_VOLUMES) {
        // A volume is entered by its path (its PATH property).
        r = zpf_navigation_open(ctx, name.c_str(), ZPF_NAVIGATION_EXACT, cb, slot());
      } else {
        const std::string target = joined(current->path, name);
        r = format.empty() ? zpf_navigation_open(ctx, target.c_str(), ZPF_NAVIGATION_EXACT, cb, slot())
                           : zpf_open_format(ctx, target.c_str(), format.c_str(), cb, slot());
      }
      return r == ZPFM_OK ? reachedFromDisk() : r;
    }
    std::vector<ZpfRoute::Level> levels;
    int64_t r = kept(current->levels.size(), levels, false);
    if (r != ZPFM_OK)
      return r;
    const ZpfOperationIdentity &shown = *levels.back().view;
    IdentityRef now;
    if (request->folder && format.empty()) {
      r = view(shown, name, flatArchive(), now);
      if (r != ZPFM_OK)
        return r;
      levels.back().view = now;
      return inArchive(std::move(levels));
    }
    if (levels.size() >= kMaxLevels)
      return ZPFM_ERR_NOT_SUPPORTED;
    ZpfOperationIdentity *nested = nullptr;
    entered = true;
    // The open that checks the member is the level's view: one question.
    r = zpf_operation_read_enter_view(&shown, name.c_str(), format.c_str(), cb, ctx, "",
                                      flatArchive() ? 1 : 0, slot(), &nested);
    std::unique_ptr<ZpfOperationIdentity> root(nested);
    if (r == ZPFM_OK)
      r = captured(folder, now);
    if (r != ZPFM_OK)
      return r;
    ZpfRoute::Level level;
    level.view = now;
    levels.push_back(level);
    return inArchive(std::move(levels));
  }

  int64_t parent() {
    if (!current || !current->shown)
      return ZPFM_ERR_INVALID_ARG;
    std::string target, focus;
    if (!routeParent(*current, target, focus))
      return ZPFM_ERR_NOT_FOUND;
    const size_t depth = current->levels.size();
    if (depth == 0 || (depth == 1 && current->levels[0].view->directory.empty())) {
      const int64_t r = zpf_navigation_open(ctx, target.c_str(), ZPF_NAVIGATION_NEAREST, cb, slot());
      return r == ZPFM_OK ? reachedFromDisk() : r;
    }
    // The folder above in the innermost level; from that level's root, the
    // folder it was entered from in the level above, in the panel's archive
    // setting (upstream's CloseOneLevel keeps the mode as it is). Either as
    // a path Up gives: the nearest folder that exists.
    const auto &innermost = *current->levels.back().view;
    const bool within = !innermost.directory.empty();
    std::vector<ZpfRoute::Level> levels;
    int64_t r = kept(within ? depth : depth - 1, levels, true);
    if (r != ZPFM_OK)
      return r;
    IdentityRef now;
    r = folderBelow(*levels.back().view,
                    within ? withoutLastPart(innermost.directory)
                           : current->levels[depth - 2].view->directory,
                    false, now);
    if (r != ZPFM_OK)
      return r;
    levels.back().view = now;
    return inArchive(std::move(levels));
  }

  int64_t refresh() {
    if (!current || !current->shown)
      return ZPFM_ERR_INVALID_ARG;
    if (current->levels.empty()) {
      const bool volumes = current->path == ZPFM_PATH_VOLUMES;
      const int64_t r =
          volumes ? zpfm_folder_open_with_callbacks(ctx, ZPFM_PATH_VOLUMES, cb, slot())
                  : zpf_navigation_open(ctx, current->path.c_str(), ZPF_NAVIGATION_REFRESH, cb, slot());
      return r == ZPFM_OK ? reachedFromDisk() : r;
    }
    std::vector<ZpfRoute::Level> levels = current->levels;
    const int64_t r = reopened(levels, levels.size(), flatArchive(), false);
    return r == ZPFM_OK ? inArchive(std::move(levels)) : r;
  }

  int64_t run(const ZpfmReadCallbacks *callbacks, int64_t *final) {
    close();
    cb = callbacks;
    int64_t r;
    switch (request->kind) {
    case ZPF_ROUTE_GO_PATH:
      r = path();
      break;
    case ZPF_ROUTE_GO_CHILD:
      r = child();
      break;
    case ZPF_ROUTE_GO_PARENT:
      r = parent();
      break;
    default:
      r = refresh();
      break;
    }
    if (entered)
      *final = 1;
    if (r != ZPFM_OK)
      close();
    return r;
  }
  // Called by the retry driver as C: no exception leaves it.
  static int64_t attempt(void *user, const ZpfmReadCallbacks *callbacks, int64_t *final) noexcept {
    try {
      return static_cast<RouteOpen *>(user)->run(callbacks, final);
    } catch (const std::bad_alloc &) {
      return ZPFM_ERR_NO_MEM;
    } catch (...) {
      return zpf::abi_exception();
    }
  }
};

// ZPF: upstream's panel says nothing of an item it knows to be a damaged
// archive, and hands it to another program. Here such an item fails with its
// error and names its type, so that it is said (zpf_open_next); one that is
// not an archive stays NO_FORMAT. A document of the Compound type (.xls,
// .doc) that 7-Zip cannot read is left to its own program.
int64_t damagedResult(ZpfmCtx *ctx, int64_t r) {
  if (r != ZPFM_ERR_NO_FORMAT || ctx->FailedOpen.empty())
    return r;
  const auto &level = ctx->FailedOpen.back();
  if (level.errorType.empty() || level.errorType == "Compound" || !level.errorFlags ||
      (level.errorFlags & kpv_ErrorFlags_IsNotArc))
    return r;
  const std::string type = "[" + level.errorType + "]";
  ctx->MessageSource = ZPF_TEXT("Cannot open the file as {0} archive");
  ctx->MessageHasArgument = true;
  ctx->MessageArgument = type.c_str();
  ctx->Message = named({}, ctx->MessageSource, type).c_str();
  if (level.errorFlags & kpv_ErrorFlags_UnexpectedEnd)
    return ZPFM_ERR_UNEXPECTED_END;
  if (level.errorFlags & (kpv_ErrorFlags_UnsupportedMethod | kpv_ErrorFlags_UnsupportedFeature))
    return ZPFM_ERR_UNSUPPORTED_METHOD;
  return ZPFM_ERR_HEADERS;
}
} // namespace

extern "C" int64_t zpf_route_new(ZpfRoute **out) {
  if (!out)
    return ZPFM_ERR_INVALID_ARG;
  *out = new (std::nothrow) ZpfRoute;
  return *out ? ZPFM_OK : ZPFM_ERR_NO_MEM;
}

extern "C" void zpf_route_free(ZpfRoute *route) {
  if (!route)
    return;
  for (auto &level : route->levels)
    if (level.held)
      zpf_operation_identity_release(level.view.get(), level.discard ? 1 : 0);
  delete route;
}

extern "C" int64_t zpf_route_copy(const ZpfRoute *route, ZpfRoute **out) {
  return zpf::entry([&]() -> int64_t {
    if (out)
      *out = nullptr;
    if (!route || !out)
      return ZPFM_ERR_INVALID_ARG;
    ZpfRoute *copy = new (std::nothrow) ZpfRoute;
    if (!copy)
      return ZPFM_ERR_NO_MEM;
    try {
      *copy = *route;
    } catch (const std::bad_alloc &) {
      delete copy;
      return ZPFM_ERR_NO_MEM;
    }
    // The panel's own state stays with the panel's route.
    copy->hidden = false;
    copy->kept = false;
    // The copy's own holds: the route keeps its, and a level it was asked to
    // leave is shown here as it is, its copy not discarded.
    for (auto &level : copy->levels) {
      level.held = false;
      level.discard = false;
    }
    for (auto &level : copy->levels) {
      if (!level.view->parent)
        continue; // the outer archive is a file: nothing to hold
      const int64_t r = zpf_operation_identity_hold(level.view.get());
      if (r != ZPFM_OK) {
        zpf_route_free(copy);
        return r;
      }
      level.held = true;
    }
    *out = copy;
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_route_text(const ZpfRoute *route, int64_t field, char *out, int64_t capacity) {
  if (!route || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::string text;
    switch (field) {
    case ZPF_ROUTE_PATH:
      if (route->shown)
        text = routePath(*route);
      break;
    case ZPF_ROUTE_ADDRESS:
    case ZPF_ROUTE_TITLE:
      if (route->shown) {
        text = routePath(*route);
        if (text == ZPFM_PATH_VOLUMES)
          text.clear();
        else if (text != "/")
          text += '/';
      }
      if (field == ZPF_ROUTE_TITLE)
        text = text.empty() ? "7zpfm" : zpf::isolated(text, text);
      break;
    case ZPF_ROUTE_PARENT:
    case ZPF_ROUTE_UP_FOCUS: {
      std::string parent, focus;
      if (route->shown && routeParent(*route, parent, focus))
        text = field == ZPF_ROUTE_PARENT ? parent : focus;
      break;
    }
    case ZPF_ROUTE_ARCHIVE:
      if (!route->levels.empty())
        text = levelArchive(*route, route->levels.size() - 1);
      break;
    case ZPF_ROUTE_ROOT:
      if (!route->levels.empty())
        text = route->levels[0].view->source.path;
      break;
    case ZPF_ROUTE_RESTORE:
      // As upstream's CApp::Save: in an archive, the folder holding the outer
      // archive (_parentFolders[0].ParentFolderPath).
      if (!route->levels.empty()) {
        const std::string &archive = route->levels[0].view->source.path;
        const size_t slash = archive.rfind('/');
        text = slash == std::string::npos || slash == 0 ? "/" : archive.substr(0, slash);
      } else if (route->shown)
        text = routePath(*route);
      break;
    default:
      return ZPFM_ERR_INVALID_ARG;
    }
    return zpf::copyText(text, out, capacity);
  });
}

extern "C" int64_t zpf_route_item_path(const ZpfRoute *route, const char *name, char *out, int64_t capacity) {
  if (!route || !route->shown || !name || !*name || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    if (route->levels.empty())
      return zpf::copyText(route->path == ZPFM_PATH_VOLUMES ? std::string(name) : joined(route->path, name),
                           out, capacity);
    // In an archive the item's folder as the route would show it entered:
    // its identity below the level's, shown (the branch of names stored
    // with a leading '/' as "/").
    const size_t last = route->levels.size() - 1;
    const std::string &directory = route->levels[last].view->directory;
    const std::string item = directory.empty() ? std::string(name) : directory + "/" + name;
    return zpf::copyText(joined(levelArchive(*route, last), shownName(item)), out, capacity);
  });
}

extern "C" int64_t zpf_route_focused_folder(const ZpfRoute *route, ZpfmFolder *folder, char *out,
                                            int64_t capacity) {
  ZpfCtxUse use(folder);
  if (!route || !route->shown || !folder || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    int64_t item = -1;
    int64_t r = zpfm_folder_sel_focus(folder, &item);
    if (r != ZPFM_OK)
      return r;
    // ".." focused: the parent, as upstream's OnSetSubFolder binds it.
    if (item < 0 && folder->Sel && folder->Sel->Dots && folder->Sel->DotsFocused)
      return zpf_route_text(route, ZPF_ROUTE_PARENT, out, capacity);
    if (item < 0)
      return 0;
    std::string text;
    ZpfmProp prop{};
    const bool volumes = route->levels.empty() && route->path == ZPFM_PATH_VOLUMES;
    if (!volumes) {
      r = zpf_item_prop(folder, item, ZPFM_ITEM_PROP_IS_FOLDER, &prop, text);
      if (r != ZPFM_OK)
        return r;
      if (prop.kind != ZPFM_KIND_BOOL || !prop.v.i64)
        return 0;
    }
    r = zpf_item_prop(folder, item, volumes ? ZPFM_ITEM_PROP_PATH : ZPFM_ITEM_PROP_NAME, &prop, text);
    if (r != ZPFM_OK)
      return r;
    if (prop.kind != ZPFM_KIND_STR || !prop.v.str || !*prop.v.str)
      return 0;
    const std::string name(prop.v.str);
    return zpf_route_item_path(route, name.c_str(), out, capacity);
  });
}

extern "C" int64_t zpf_space_path(const ZpfRoute *route, ZpfmFolder *folder, char *out, int64_t capacity) {
  ZpfCtxUse use(folder);
  if (!route || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  // In Volumes the focused volume, as Alt+Left and Alt+Right take it.
  if (route->shown && route->levels.empty() && route->path == ZPFM_PATH_VOLUMES) {
    const int64_t r = zpf_route_focused_folder(route, folder, out, capacity);
    return r == 0 ? zpf::copyText("", 0, out, capacity) : r;
  }
  return zpf_route_text(route, route->levels.empty() ? ZPF_ROUTE_PATH : ZPF_ROUTE_ROOT, out, capacity);
}

extern "C" int64_t zpf_space_existing(const char *path, char *out, int64_t capacity) {
  if (!path || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::string at = *path == '/' ? path : "";
    // Up a name at a time past what is not there, or cannot be read (no
    // read of its space could take it), and what the system does not take
    // whole; out of memory ends the walk.
    while (!at.empty()) {
      if (at.size() < PATH_MAX) {
        const auto there = zpf::os::presence(at.c_str(), true);
        if (there.kind == zpf::os::Presence::There)
          break;
        if (there.error == ENOMEM)
          return ZPFM_ERR_NO_MEM;
      }
      const size_t slash = at.rfind('/');
      at = at == "/" ? std::string() : slash == 0 ? "/" : at.substr(0, slash);
    }
    return zpf::copyText(at, out, capacity);
  });
}

struct ZpfAddressList {
  struct Entry {
    int64_t kind;
    int64_t indent;
    std::string label;
    std::string path;
  };
  std::vector<Entry> entries;
  int64_t volumes = ZPFM_OK;
  // The folders along the path come first, each one indent deeper.
  void add(int64_t kind, const std::string &label, const std::string &path) {
    entries.push_back({kind, (int64_t)entries.size(), label, path});
  }
};

namespace {
// Each part of identity (archive names) below base, as the route shows it:
// folders, the last one of kind; an empty name, the branch of names stored
// with a leading '/', as "/", as upstream shows an empty part.
void addressParts(ZpfAddressList &list, const std::string &base, const std::string &identity, int64_t kind) {
  for (size_t start = 0; !identity.empty();) {
    const size_t end = identity.find('/', start);
    // As the address shows the folder (archiveShownPath).
    const auto label =
        zpf::archiveShownPath(identity.substr(start, end == std::string::npos ? end : end - start));
    list.add(end == std::string::npos ? kind : ZPF_ADDRESS_FOLDER, label.empty() ? "/" : label,
             joined(base, shownName(identity.substr(0, end))));
    if (end == std::string::npos)
      break;
    start = end + 1;
  }
}
// Whether path is a folder; a stat that ran out of memory ends the address
// list as out of memory, any other failure is "not a folder".
bool isFolder(const std::string &path) {
  struct stat st{};
  if (path.empty())
    return false;
  if (zpf::os::stat(path.c_str(), &st) == 0)
    return S_ISDIR(st.st_mode);
  if (errno == ENOMEM)
    throw std::bad_alloc();
  return false;
}
} // namespace

extern "C" int64_t zpf_route_address_list(const ZpfRoute *route, ZpfAddressList **out) {
  if (out)
    *out = nullptr;
  if (!route || !out)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    auto list = std::make_unique<ZpfAddressList>();
    if (route->shown && (!route->levels.empty() || route->path != ZPFM_PATH_VOLUMES)) {
      // The folders on disk, the archive's file last when the route is in one.
      const std::string disk = route->levels.empty() ? route->path : route->levels[0].view->source.path;
      list->add(ZPF_ADDRESS_FOLDER, "/", "/");
      for (size_t start = 1; start < disk.size();) {
        const size_t end = disk.find('/', start);
        const bool last = end == std::string::npos;
        list->add(last && !route->levels.empty() ? ZPF_ADDRESS_ARCHIVE : ZPF_ADDRESS_FOLDER,
                  disk.substr(start, last ? end : end - start), disk.substr(0, end));
        start = last ? disk.size() : end + 1;
      }
      // Then each level's folders, and each archive opened inside the last.
      for (size_t i = 0; i < route->levels.size(); ++i) {
        const auto &view = *route->levels[i].view;
        if (i > 0)
          addressParts(*list, levelFolder(*route, i - 1), view.member, ZPF_ADDRESS_ARCHIVE);
        addressParts(*list, levelArchive(*route, i), view.directory, ZPF_ADDRESS_FOLDER);
      }
    }
#ifdef __APPLE__
    const std::string home = zpf::home_folder();
    const std::string documents = home.empty() ? home : home + "/Documents";
#else
    const std::string documents = zpf::documents_folder();
#endif
    // Labelled in the frontend's words, as upstream's Documents and Computer;
    // Volumes as the panel's address names them (ZPF_FRONTEND_TEXT_VOLUMES).
    const zpf::Text t = zpf::user_text();
    if (isFolder(documents))
      list->entries.push_back({ZPF_ADDRESS_DOCUMENTS, 0, t(ZPF_TEXT("Documents")), documents});
    list->entries.push_back({ZPF_ADDRESS_VOLUMES, 0,
                             zpf::frontend_text(ZPF_FRONTEND_TEXT_VOLUMES, nullptr, nullptr, t),
                             ZPFM_PATH_VOLUMES});
    // The volumes as Volumes lists them: a network one unread, from the
    // mount table (a stat would wait on a server that stopped answering).
    std::vector<zpf::VolumeRecord> volumes;
    errno = 0;
    if (!zpf::mounted_volumes(volumes))
      list->volumes = zpf::read_result(errno ? errno : EIO);
    for (const auto &volume : volumes)
      if (zpf::remote_volume(volume) || isFolder(volume.path))
        list->entries.push_back({ZPF_ADDRESS_VOLUME, 1, volume.path, volume.path});
    *out = list.release();
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_address_list_count(const ZpfAddressList *list) {
  return list ? (int64_t)list->entries.size() : 0;
}

extern "C" int64_t zpf_address_list_entry(const ZpfAddressList *list, int64_t index, ZpfAddressEntry *out) {
  if (!list || !out || index < 0 || (size_t)index >= list->entries.size())
    return ZPFM_ERR_INVALID_ARG;
  const auto &entry = list->entries[(size_t)index];
  *out = {entry.kind, entry.indent, entry.label.c_str(), entry.path.c_str()};
  return ZPFM_OK;
}

extern "C" int64_t zpf_address_list_volumes(const ZpfAddressList *list) {
  return list ? list->volumes : ZPFM_ERR_INVALID_ARG;
}

extern "C" void zpf_address_list_free(ZpfAddressList *list) {
  delete list;
}

namespace {
// The location a watch is for: the route's own (an archive's view by its
// file), or the one the request leads to.
std::string watchedLocation(const ZpfRoute &route, const ZpfRouteRequest *request) {
  const std::string shown = route.shown ? routePath(route) : std::string();
  if (!request || request->kind == ZPF_ROUTE_GO_REFRESH)
    return route.levels.empty() ? shown : route.levels[0].view->source.path;
  switch (request->kind) {
  case ZPF_ROUTE_GO_PATH:
    return boundOnDisk(trimmedPath(request->text));
  case ZPF_ROUTE_GO_CHILD:
    return shown == ZPFM_PATH_VOLUMES ? std::string(request->text) : joined(shown, request->text);
  default: {
    std::string parent, focus;
    return route.shown && routeParent(route, parent, focus) ? parent : shown;
  }
  }
}
} // namespace

extern "C" int64_t zpf_route_watch(const ZpfRoute *route, const ZpfRouteRequest *request, int64_t part,
                                   char *out, int64_t capacity) {
  if (!route || (request && !requestValid(request)) || part < ZPF_REFRESH_WATCH_PATH ||
      part > ZPF_REFRESH_WATCH_PARENT || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const std::string location = watchedLocation(*route, request);
    if (location == ZPFM_PATH_VOLUMES)
      return ZPFM_ERR_NOT_SUPPORTED;
    if (location.empty() || location[0] != '/')
      return ZPFM_ERR_INVALID_ARG;
    // A location that has gone is watched for from the nearest folder above.
    std::string path = location, next;
    struct stat info{};
    while (zpf::os::stat(path.c_str(), &info) != 0 && path != "/") {
      const auto slash = path.rfind('/');
      next = path.substr(slash + 1);
      path = slash == 0 ? "/" : path.substr(0, slash);
    }
    std::string text;
    if (part == ZPF_REFRESH_WATCH_PATH)
      text = path;
    else if (part == ZPF_REFRESH_WATCH_ENTRY)
      text = path != location && S_ISDIR(info.st_mode) ? next : std::string();
    else if (path != "/") {
      const auto slash = path.rfind('/');
      text = slash == 0 ? "/" : path.substr(0, slash);
    }
    return zpf::copyText(text, out, capacity);
  });
}

extern "C" int64_t zpf_refresh_setting(ZpfExtractSettingsGet get, int64_t *on) {
  return zpf::entry([&]() -> int64_t {
    if (!get || !on)
      return ZPFM_ERR_INVALID_ARG;
    ZpfmSetting value{};
    const int64_t read = get("FM/AutoRefresh", ZPFM_SETTING_BOOL, &value, nullptr, 0);
    // The core's settings store that cannot be read at all gives every setting
    // its default, as the startup warning says (zpf_settings_store_warning_text):
    // on, with nothing more to say. Out of memory or descriptors is said.
    if (read != ZPFM_OK && read != ZPFM_ERR_NOT_FOUND && read != ZPFM_ERR_NO_MEM &&
        read != ZPFM_ERR_TOO_MANY_FILES && NZpfm::NKv::State() < 0) {
      *on = 1;
      return ZPFM_OK;
    }
    *on = read == ZPFM_ERR_NOT_FOUND || (read == ZPFM_OK && value.number != 0);
    return read == ZPFM_ERR_NOT_FOUND ? ZPFM_OK : read;
  });
}

extern "C" int64_t zpf_refresh_setting_save(ZpfExtractSettingsSet set, int64_t on) {
  if (!set || (on != 0 && on != 1))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    ZpfmSetting value{};
    value.number = on;
    return set("FM/AutoRefresh", ZPFM_SETTING_BOOL, &value);
  });
}

extern "C" int64_t zpf_route_depth(const ZpfRoute *route) {
  return route ? (int64_t)route->levels.size() : ZPFM_ERR_INVALID_ARG;
}

extern "C" int64_t zpf_route_flat(const ZpfRoute *route) {
  if (!route)
    return ZPFM_ERR_INVALID_ARG;
  return (route->levels.empty() ? route->flat : route->levels.back().view->flat) ? 1 : 0;
}

extern "C" int64_t zpf_flat_view(const ZpfRoute *route, ZpfFlatView *settings, int64_t action) {
  if (!settings || (action != ZPF_FLAT_VIEW_SETTING && action != ZPF_FLAT_VIEW_TOGGLE) ||
      (settings->disk != 0 && settings->disk != 1) || (settings->archive != 0 && settings->archive != 1))
    return ZPFM_ERR_INVALID_ARG;
  // ChangeFlatMode: the archive setting inside an archive, else the disk one
  // (the drives folder too, which lists nothing flat).
  int64_t &setting = route && !route->levels.empty() ? settings->archive : settings->disk;
  if (action == ZPF_FLAT_VIEW_TOGGLE)
    setting = setting ? 0 : 1;
  return setting;
}

extern "C" int64_t zpf_flat_view_load(ZpfExtractSettingsGet get, ZpfFlatView settings[2],
                                      const char **failed_key) {
  if (!get || !settings)
    return ZPFM_ERR_INVALID_ARG;
  int64_t result = ZPFM_OK;
  for (int i = 0; i < 2; ++i) {
    ZpfmSetting value{};
    const char *key = i ? "FM/FlatViewArc1" : "FM/FlatViewArc0";
    const int64_t r = get(key, ZPFM_SETTING_BOOL, &value, nullptr, 0);
    settings[i].archive = r == ZPFM_OK && value.number != 0 ? 1 : 0;
    if (r != ZPFM_OK && r != ZPFM_ERR_NOT_FOUND && result == ZPFM_OK) {
      result = r;
      if (failed_key)
        *failed_key = key;
    }
  }
  return result;
}

extern "C" int64_t zpf_flat_view_save(ZpfExtractSettingsSet set, const ZpfFlatView settings[2]) {
  if (!set || !settings)
    return ZPFM_ERR_INVALID_ARG;
  for (int i = 0; i < 2; ++i)
    if (settings[i].archive != 0 && settings[i].archive != 1)
      return ZPFM_ERR_INVALID_ARG;
  for (int i = 0; i < 2; ++i) {
    ZpfmSetting value{};
    value.number = settings[i].archive;
    const int64_t r = set(i ? "FM/FlatViewArc1" : "FM/FlatViewArc0", ZPFM_SETTING_BOOL, &value);
    if (r != ZPFM_OK)
      return r;
  }
  return ZPFM_OK;
}

namespace {
bool isFolderOnDisk(const std::string &path) {
  struct stat st{};
  return path == ZPFM_PATH_VOLUMES ||
         (!path.empty() && path[0] == '/' && zpf::os::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode));
}
} // namespace

extern "C" int64_t zpf_route_reads_archive(const ZpfRoute *route, const ZpfRouteRequest *request) {
  if (!route || !requestValid(request))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    if (!route->levels.empty())
      return 1;
    switch (request->kind) {
    case ZPF_ROUTE_GO_PATH:
      return !(request->format && *request->format) && isFolderOnDisk(boundOnDisk(trimmedPath(request->text)))
                 ? 0
                 : 1;
    case ZPF_ROUTE_GO_CHILD:
      if (request->format && *request->format)
        return 1;
      return isFolderOnDisk(route->path == ZPFM_PATH_VOLUMES ? std::string(request->text)
                                                             : joined(route->path, request->text))
                 ? 0
                 : 1;
    default:
      return 0;
    }
  });
}

extern "C" int64_t zpf_route_leaving(const ZpfRoute *route, const ZpfRouteRequest *request) {
  if (!route || !requestValid(request))
    return ZPFM_ERR_INVALID_ARG;
  const auto depth = (int64_t)route->levels.size();
  return zpf::entry([&]() -> int64_t {
    switch (request->kind) {
    case ZPF_ROUTE_GO_PATH: {
      const std::string target = trimmedPath(request->text);
      // The top leaves every level, text that is no absolute path opened as
      // the nearest folder too (opensTop); nothing is left for a path the
      // open refuses before it opens anything.
      if (opensTop(target, request->reach))
        return depth;
      if (target.empty() || target[0] != '/')
        return 0;
      if (request->format && *request->format)
        return depth;
      return depth - 1 - levelHolding(*route, target);
    }
    case ZPF_ROUTE_GO_PARENT:
      return depth && route->levels.back().view->directory.empty() ? 1 : 0;
    default:
      return 0;
    }
  });
}

extern "C" int64_t zpf_route_level(const ZpfRoute *route, int64_t index, ZpfOperationIdentity **identity,
                                   char *name, int64_t capacity) {
  if (identity)
    *identity = nullptr;
  if (!route || index < 0 || index >= (int64_t)route->levels.size() || capacity < 0 || (!name && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // As upstream's question names the level (CFolderLink::RelPath): its
    // path from the folder it was opened in.
    const std::string text = index > 0 ? shownName(route->levels[(size_t)index].view->member) : std::string();
    if (identity)
      *identity = new ZpfOperationIdentity(*route->levels[(size_t)index].view);
    return zpf::copyText(text, name, capacity);
  });
}

extern "C" int64_t zpf_route_leave(ZpfRoute *route, int64_t index, int64_t discard, int64_t updated) {
  if (!route || index < 0 || index >= (int64_t)route->levels.size() || (discard != 0 && discard != 1) ||
      (updated != 0 && updated != 1))
    return ZPFM_ERR_INVALID_ARG;
  auto &level = route->levels[(size_t)index];
  level.discard = discard != 0;
  if (updated)
    for (int64_t i = 0; i < index; ++i)
      route->levels[(size_t)i].stale = true;
  return ZPFM_OK;
}

extern "C" int64_t zpf_route_open(const ZpfRoute *current, ZpfmCtx *ctx, const ZpfRouteRequest *request,
                                  const ZpfmReadCallbacks *callbacks, ZpfmFolder **folder, ZpfRoute **reached,
                                  int64_t *prompts) {
  ZpfCtxUse use(ctx);
  if (folder)
    *folder = nullptr;
  if (reached)
    *reached = nullptr;
  if (prompts)
    *prompts = 0;
  if (!ctx || !folder || !reached || !requestValid(request) ||
      (callbacks && callbacks->struct_size != sizeof(*callbacks)))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    RouteOpen open{current, ctx, request};
    const int64_t r = zpf_password_run(callbacks, RouteOpen::attempt, &open, prompts);
    if (r != ZPFM_OK)
      return request->kind == ZPF_ROUTE_GO_CHILD ? damagedResult(ctx, r) : r;
    *folder = open.folder;
    *reached = open.reached.release();
    open.folder = nullptr;
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_route_adopt(ZpfRoute *current, ZpfRoute *reached) {
  return zpf::entry([&]() -> int64_t {
    if (!current || !reached || current == reached)
      return ZPFM_ERR_INVALID_ARG;
    // No caller drops a changed copy unasked: a held level reached does not
    // show, changed and not left declined (zpf_route_leave; an update leaves
    // it unchanged), refuses the route before anything changes.
    for (const auto &old : current->levels) {
      if (!old.held || old.discard || zpf_operation_identity_modified(old.view.get()) != ZPFM_TRUE)
        continue;
      bool shown = false;
      for (const auto &level : reached->levels)
        shown = shown || zpf_operation_identity_same_level(old.view.get(), level.view.get()) == ZPFM_TRUE;
      if (!shown)
        return ZPFM_ERR_CHANGED;
    }
    for (auto &level : reached->levels) {
      if (!level.view->parent)
        continue; // the outer archive is a file: nothing to hold
      bool kept = false;
      for (auto &old : current->levels)
        if (old.held && zpf_operation_identity_same_level(old.view.get(), level.view.get()) == ZPFM_TRUE) {
          old.held = false;
          kept = true;
          break;
        }
      level.held = kept || zpf_operation_identity_hold(level.view.get()) == ZPFM_OK;
    }
    // A level left now ends its hold, discarding a copy the user declined to
    // update; until then a failed open left the panel showing it, still held.
    for (auto &old : current->levels)
      if (old.held)
        zpf_operation_identity_release(old.view.get(), old.discard ? 1 : 0);
    const bool hidden = current->hidden, kept = current->kept;
    *current = std::move(*reached);
    current->hidden = hidden;
    current->kept = kept;
    delete reached;
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_route_visit(ZpfRoute *route, ZpfmCtx *ctx, int64_t event) {
  ZpfCtxUse use(ctx);
  if (!route || !ctx || event < ZPF_ROUTE_VISIT_LISTED || event > ZPF_ROUTE_VISIT_SHOWN)
    return ZPFM_ERR_INVALID_ARG;
  bool keep = false;
  switch (event) {
  case ZPF_ROUTE_VISIT_LISTED:
    keep = !route->hidden;
    break;
  case ZPF_ROUTE_VISIT_HIDDEN:
    route->hidden = true;
    break;
  case ZPF_ROUTE_VISIT_SHOWN:
    keep = route->hidden && !route->kept;
    route->hidden = false;
    break;
  default: // Auto Refresh's listing (TIMER)
    break;
  }
  if (!keep || !route->shown)
    return ZPFM_OK;
  route->kept = true;
  return zpf::entry(
      [&]() -> int64_t { return zpf_places_save(ctx, ZPFM_PLACES_HISTORY, -1, routePath(*route).c_str()); });
}
