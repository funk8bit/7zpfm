// The Copy and Move dialog's destination, read as upstream's file manager reads
// it (port/abi/transfer/zpfm_transfer_target.h), and the policy around a
// transfer that needs no engine (zpfm_transfer_run.h): offers, refusals,
// questions, pasted sources and drops.
#include "../os/os_edge.hpp"
#include "../../abi/transfer/zpfm_transfer_target.h"
#include "../../abi/transfer/zpfm_transfer_run.h"
#include "../../abi/navigation/zpfm_navigation.h"
#include "../../abi/naming/zpfm_naming.h"
#include "../../abi/replace/zpfm_replace.h"
#include "../../abi/zpfm_settings.h"
#include "../../abi/options/zpfm_options.h"
#include "../ops/zpf_folder.h"
#include "../os/linux_paths.hpp"
#include "../os/system_result.hpp"
#include "text.hpp"

#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <set>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace {
// path made absolute against base, "." and ".." resolved by name, with no
// trailing '/' (except the root).
std::string absolute(const char *base, const char *path) {
  std::string out(256, '\0');
  auto n = zpf_navigation_absolute(base, path, out.data(), static_cast<int64_t>(out.size()));
  if (n > static_cast<int64_t>(out.size())) {
    out.resize(static_cast<size_t>(n));
    n = zpf_navigation_absolute(base, path, out.data(), n);
  }
  if (n <= 0)
    throw n == ZPFM_ERR_NO_MEM ? ZPFM_ERR_NO_MEM : ZPFM_ERR_INVALID_ARG;
  out.resize(static_cast<size_t>(n - 1));
  return out;
}
std::string parent(const std::string &path) {
  const auto slash = path.find_last_of('/');
  return slash == 0 || slash == std::string::npos ? "/" : path.substr(0, slash);
}
} // namespace

extern "C" int64_t zpf_transfer_target_abi_version(void) {
  return ZPF_TRANSFER_TARGET_ABI_VERSION;
}

extern "C" int64_t zpf_transfer_target(const ZpfTransferTarget *t, int64_t *kind, char *out,
                                       int64_t capacity) {
  if (!t || t->struct_size != sizeof(*t) || !t->text || !t->source || !t->items || t->count < 1 ||
      (t->filesystem != 0 && t->filesystem != 1) || !kind || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  for (int64_t i = 0; i < t->count; ++i)
    if (!t->items[i] || !*t->items[i])
      return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const std::string text = t->text;
    // Nothing typed, a relative path with no folder to resolve it against, or
    // the other panel when it shows no folder (the volumes), as upstream says.
    const bool located = t->source[0] == '/';
    const std::string virtualOther = t->other && t->other[0] != '/' ? t->other : "";
    if (text.empty() || (text[0] != '/' && !located) ||
        (!virtualOther.empty() && (text == virtualOther || text == virtualOther + "/"))) {
      *kind = ZPF_TARGET_UNSUPPORTED;
      return zpf::copyText("", out, capacity);
    }
    const std::string path = absolute(located ? t->source : "/", t->text);
    // A nested archive's private copy, or anything beside it, changes only
    // through its level: written there, the change is lost when the level is
    // left, which asks nothing about it.
    if (zpf::private_stage(path)) {
      *kind = ZPF_TARGET_UNSUPPORTED;
      return zpf::copyText("", out, capacity);
    }
    // A trailing separator, ".", or ".." names a folder.
    const auto slash = text.find_last_of('/');
    const std::string last = slash == std::string::npos ? text : text.substr(slash + 1);
    const bool folderForm = last.empty() || last == "." || last == "..";
    if (located) {
      const auto source = absolute("/", t->source);
      if (path == source || (t->count == 1 && path == absolute(source.c_str(), t->items[0]))) {
        *kind = ZPF_TARGET_ITSELF;
        return zpf::copyText(path, out, capacity);
      }
      // A selected folder, or a path inside one, as upstream's IsDestChild.
      for (int64_t i = 0; i < t->count; ++i) {
        const auto selected = absolute(source.c_str(), t->items[i]);
        struct stat item{};
        if ((path == selected || path.compare(0, selected.size() + 1, selected + "/") == 0) &&
            !zpf::os::lstat(selected.c_str(), &item) && S_ISDIR(item.st_mode)) {
          *kind = ZPF_TARGET_INSIDE;
          return zpf::copyText(path, out, capacity);
        }
      }
    }
    if (t->other && t->other[0] == '/' && path == absolute("/", t->other)) {
      *kind = ZPF_TARGET_OTHER_PANEL;
      return zpf::copyText(path, out, capacity);
    }
    // The nearest part that exists decides: a folder takes the items (or one
    // item's new name), a file is the archive to copy into. A part that cannot
    // be examined is taken as a folder; making it then says why it fails.
    std::string probe = path;
    struct stat st{};
    bool found = false, unknown = false;
    for (;;) {
      if (!zpf::os::stat(probe.c_str(), &st)) {
        found = true;
        break;
      }
      if (errno != ENOENT && errno != ENOTDIR) {
        unknown = true;
        break;
      }
      if (probe == "/")
        break;
      probe = parent(probe);
    }
    // A path below the other panel's folder inside the archive that panel
    // shows is that panel's, as its folder is: the run goes there through
    // the panel's view, so an archive inside an archive it holds changes in
    // its level, which asks as it is left (zpfm_transfer_run.h).
    if (found && S_ISREG(st.st_mode) && t->other && t->other[0] == '/') {
      const auto shown = absolute("/", t->other);
      if (path.compare(0, shown.size() + 1, shown + "/") == 0 &&
          (shown == probe || shown.compare(0, probe.size() + 1, probe + "/") == 0)) {
        *kind = ZPF_TARGET_OTHER_PANEL;
        return zpf::copyText(path, out, capacity);
      }
    }
    // One item onto an existing file's name is that file, replaced after the
    // transfer asks, as upstream copies one item to the path typed for it;
    // a path inside a file, or several items, go into it as an archive.
    if (found && S_ISREG(st.st_mode) && probe == path && !folderForm && t->count == 1 && t->filesystem)
      *kind = ZPF_TARGET_NAME;
    else if (found && S_ISREG(st.st_mode))
      *kind = ZPF_TARGET_ARCHIVE;
    else if (unknown || (found && S_ISDIR(st.st_mode)))
      *kind = !folderForm && t->count == 1 && t->filesystem ? ZPF_TARGET_NAME : ZPF_TARGET_FOLDER;
    else {
      *kind = ZPF_TARGET_UNSUPPORTED;
      return zpf::copyText("", out, capacity);
    }
    return zpf::copyText(path, out, capacity);
  });
}

extern "C" int64_t zpf_transfer_target_make(int64_t kind, const char *path) {
  if ((kind != ZPF_TARGET_FOLDER && kind != ZPF_TARGET_NAME) || !path || path[0] != '/')
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const std::string folder = kind == ZPF_TARGET_NAME ? parent(path) : std::string(path);
    std::string made;
    size_t at = 1;
    while (at <= folder.size()) {
      auto end = folder.find('/', at);
      if (end == std::string::npos)
        end = folder.size();
      if (end > at) {
        made += "/" + folder.substr(at, end - at);
        if (zpf::os::mkdir(made.c_str(), 0777)) {
          const int error = errno;
          struct stat st{};
          if (error != EEXIST)
            return zpf::write_result(error);
          // What has the name: a folder, a link to one too, is gone through;
          // one that cannot be examined gives its reason; anything else is in
          // the way, a link that leads nowhere too.
          if (zpf::os::stat(made.c_str(), &st)) {
            if (errno != ENOENT && errno != ENOTDIR)
              return zpf::write_result();
            return ZPFM_ERR_EXISTS;
          }
          if (!S_ISDIR(st.st_mode))
            return ZPFM_ERR_EXISTS;
        }
      }
      at = end + 1;
    }
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_transfer_target_offer(const char *folder, char *out, int64_t capacity) {
  if (!folder || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    if (folder[0] != '/')
      return zpf::copyText("", out, capacity);
    std::string path = absolute("/", folder);
    struct stat st{};
    while (path != "/" && (zpf::os::stat(path.c_str(), &st) || !S_ISDIR(st.st_mode)))
      path = parent(path);
    return zpf::copyText(path == "/" ? path : path + "/", out, capacity);
  });
}

extern "C" int64_t zpf_transfer_drop_key(int64_t copy, int64_t move, int64_t link) {
  if (copy)
    return link ? ZPF_DROP_KEY_NONE : move ? ZPF_DROP_KEY_LINK : ZPF_DROP_KEY_COPY;
  if (move)
    return link ? ZPF_DROP_KEY_NONE : ZPF_DROP_KEY_MOVE;
  return link ? ZPF_DROP_KEY_LINK : ZPF_DROP_KEY_NONE;
}
namespace {
// The effect a drop's keys give, as upstream's GetEffect: a link is never
// made; a key the source allows decides; else a copy, or a move when every
// item is on the destination's drive. 0: no drop.
int64_t dropEffect(const ZpfDropRequest &r) {
  const bool copy = r.allowed & ZPF_DROP_ALLOW_COPY, move = r.allowed & ZPF_DROP_ALLOW_MOVE;
  if (r.key == ZPF_DROP_KEY_LINK)
    return 0;
  if (r.key == ZPF_DROP_KEY_COPY && copy)
    return ZPF_DROP_ALLOW_COPY;
  if (r.key == ZPF_DROP_KEY_MOVE && move)
    return ZPF_DROP_ALLOW_MOVE;
  if (move && r.same_volume)
    return ZPF_DROP_ALLOW_MOVE;
  return copy ? ZPF_DROP_ALLOW_COPY : 0;
}
bool dropValid(const ZpfDropRequest *r) {
  auto flag = [](int64_t v) {
    return v == 0 || v == 1;
  };
  return r && r->struct_size == sizeof(ZpfDropRequest) && r->target >= ZPF_DROP_ON_FOLDER &&
         r->target <= ZPF_DROP_ON_VOLUMES && flag(r->window) && flag(r->folder_row) && flag(r->own) &&
         flag(r->right) && r->key >= ZPF_DROP_KEY_NONE && r->key <= ZPF_DROP_KEY_LINK && r->allowed >= 0 &&
         r->allowed <= (ZPF_DROP_ALLOW_COPY | ZPF_DROP_ALLOW_MOVE) && flag(r->same_volume) &&
         flag(r->source_panel);
}
// A folder on disk the drop goes into (upstream's IsFsFolderPath): the panel's
// folder on disk, or a volume's row; never the window.
bool dropOnDisk(const ZpfDropRequest &r) {
  return !r.window && (r.target == ZPF_DROP_ON_FOLDER || (r.target == ZPF_DROP_ON_VOLUMES && r.folder_row));
}
int64_t dropMenu(const ZpfDropRequest &r) {
  if (r.target == ZPF_DROP_ON_ARCHIVE)
    return ZPF_DROP_MENU_COPY_TO;
  return dropOnDisk(r) ? ZPF_DROP_MENU_COPY | ZPF_DROP_MENU_MOVE | ZPF_DROP_MENU_ADD : ZPF_DROP_MENU_ADD;
}
int64_t toRow(const ZpfDropRequest &r) {
  return !r.window && r.folder_row && r.target != ZPF_DROP_ON_ARCHIVE ? ZPF_DROP_TO_ROW : 0;
}
} // namespace

extern "C" int64_t zpf_transfer_drop(const ZpfDropRequest *request) {
  if (!dropValid(request))
    return ZPFM_ERR_INVALID_ARG;
  const ZpfDropRequest &r = *request;
  // "we don't allow to drop to source panel" (PositionCursor): its list and
  // the rest of it; outside the panels the window takes it.
  if (r.source_panel && !r.window)
    return ZPF_DROP_REFUSE;
  // A drop whose keys give no effect never reaches Drop (DragOver said none).
  const int64_t effect = dropEffect(r);
  if (!effect)
    return ZPF_DROP_REFUSE;
  if (r.right)
    return ZPF_DROP_MENU | dropMenu(r);
  // The window outside the panels: always a new archive.
  if (r.window)
    return ZPF_DROP_ADD;
  // "we don't want move to archive operation here": a copy, into the
  // archive's current folder, asked first.
  if (r.target == ZPF_DROP_ON_ARCHIVE)
    return ZPF_DROP_CONFIRM;
  // ZPF: upstream asks to copy onto its drive list and then fails (CFSDrives
  // has no CopyFrom): Volumes outside a volume's row take no drop.
  if (!dropOnDisk(r))
    return ZPF_DROP_REFUSE;
  // Another program's files make an archive in the folder; 7-Zip's own are
  // copied or moved there.
  if (!r.own)
    return ZPF_DROP_ADD | toRow(r);
  return (effect == ZPF_DROP_ALLOW_MOVE ? ZPF_DROP_MOVE : 0) | toRow(r);
}

extern "C" int64_t zpf_transfer_drop_panel(int64_t focused, int64_t source, int64_t two) {
  if ((focused != 0 && focused != 1) || (source != 0 && source != 1 && source != ZPF_DROP_NO_PANEL) ||
      (two != 0 && two != 1))
    return ZPFM_ERR_INVALID_ARG;
  // DragBegin: the other panel when two show, else the source's; otherwise
  // the focused one (SetFocusedPanel, DragEnd).
  if (source == ZPF_DROP_NO_PANEL)
    return focused;
  return two ? 1 - source : source;
}

extern "C" int64_t zpf_transfer_drop_choice(const ZpfDropRequest *request, int64_t item) {
  const int64_t policy = zpf_transfer_drop(request);
  if (policy < 0 || !(policy & ZPF_DROP_MENU))
    return ZPFM_ERR_INVALID_ARG;
  if (item == 0)
    return ZPF_DROP_REFUSE;
  if ((item & (item - 1)) || !(item & policy))
    return ZPFM_ERR_INVALID_ARG;
  switch (item) {
  case ZPF_DROP_MENU_COPY:
    return toRow(*request);
  case ZPF_DROP_MENU_MOVE:
    return ZPF_DROP_MOVE | toRow(*request);
  case ZPF_DROP_MENU_COPY_TO:
    return ZPF_DROP_CONFIRM;
  case ZPF_DROP_MENU_ADD:
    return ZPF_DROP_ADD | toRow(*request);
  default:
    return ZPFM_ERR_INVALID_ARG;
  }
}

extern "C" int64_t zpf_transfer_drop_menu_text(int64_t item, ZpfTextLookup lookup, void *user, char *out,
                                               int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    switch (item) {
    case 0:
      return zpf::copyText(t(ZPF_TEXT("Cancel")), out, capacity);
    case ZPF_DROP_MENU_COPY:
      return zpf::copyText(t(ZPF_TEXT("Copy")), out, capacity);
    case ZPF_DROP_MENU_MOVE:
      return zpf::copyText(t(ZPF_TEXT("Move")), out, capacity);
    case ZPF_DROP_MENU_COPY_TO:
      return zpf::copyText(t(ZPF_TEXT("Copy to:")) + " " + t(ZPF_TEXT("<Archive>")), out, capacity);
    case ZPF_DROP_MENU_ADD:
      return zpf::copyText(t(ZPF_TEXT("Add to archive...")), out, capacity);
    default:
      return ZPFM_ERR_INVALID_ARG;
    }
  });
}

extern "C" int64_t zpf_transfer_drop_folder(const char *folder, const char *first, const char *temporary,
                                            char *out, int64_t capacity) {
  if (capacity < 0 || (!out && capacity) || ((!folder || !*folder) && (!first || first[0] != '/')))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    if (folder && *folder) {
      std::string path = folder;
      while (path.size() > 1 && path.back() == '/')
        path.pop_back();
      return zpf::copyText(path, out, capacity);
    }
    const std::string where = parent(absolute("/", first));
    // A folder as it is reached: resolved through links when it can be, as
    // the scratch store gives its paths (macOS's TMPDIR is a link's path).
    auto resolved = [](std::string path) {
      while (path.size() > 1 && path.back() == '/')
        path.pop_back();
      std::string real;
      if (!zpf::os::realpath(path.c_str(), real))
        return real;
      if (errno == ENOMEM)
        throw ZPFM_ERR_NO_MEM;
      return path;
    };
    const std::string at = resolved(where);
    // "we don't want archive to be created in temp directory" (IsFolderInTemp).
    auto in = [&](const std::string &given) {
      for (const std::string &base : {given, resolved(given)})
        for (const std::string &folder : {where, at})
          if (base.size() > 1 && base[0] == '/' &&
              (folder == base || (folder.size() > base.size() && folder.compare(0, base.size(), base) == 0 &&
                                  folder[base.size()] == '/')))
            return true;
      return false;
    };
    std::string tmpdir;
    zpf::os::getenv("TMPDIR", tmpdir);
    if (in("/tmp") || (!tmpdir.empty() && in(tmpdir)) || (temporary && *temporary && in(temporary))) {
      const std::string home = zpf::home_folder();
      return zpf::copyText(home.empty() ? std::string("/") : home, out, capacity);
    }
    return zpf::copyText(where, out, capacity);
  });
}

extern "C" int64_t zpf_transfer_offer(const char *folder, const char *other, const char *item, char *out,
                                      int64_t capacity) {
  if (!folder || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // Copy to Same: the item's own name (GetItemName: a Flat View item's
    // without its folder), which the dialog resolves against the panel's
    // folder.
    if (item) {
      const char *slash = std::strrchr(item, '/');
      return zpf::copyText(slash ? slash + 1 : item, out, capacity);
    }
    // The other panel's folder (GetFsPath): nothing for one that shows no
    // folder on disk, such as the volumes.
    if (other) {
      if (other[0] != '/')
        return zpf::copyText("", out, capacity);
      std::string path = other;
      if (path.back() != '/')
        path += '/';
      return zpf::copyText(path, out, capacity);
    }
    return zpf_transfer_target_offer(folder, out, capacity);
  });
}

extern "C" int64_t zpf_transfer_refusal_text(int64_t kind, int64_t move, const char *path, int64_t made,
                                             ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    const std::string where = path ? path : "";
    std::string text;
    switch (kind) {
    case ZPF_TARGET_ITSELF:
      text = t(ZPF_TEXT("Cannot copy files onto itself"));
      break;
    case ZPF_TARGET_INSIDE:
      // ZPF: upstream swaps the copy and move wording; each says its own.
      text = (move ? t(ZPF_TEXT("Cannot move folder onto itself : %1"), where.c_str())
                   : t(ZPF_TEXT("Cannot copy folder onto itself : %1"), where.c_str()));
      break;
    case ZPF_TARGET_FOLDER:
    case ZPF_TARGET_NAME:
      // The folder that could not be made, with its '/', as upstream names
      // it: for one item's new path, its folder.
      if (made != ZPFM_OK) {
        std::string folder = where;
        if (kind == ZPF_TARGET_NAME)
          folder.erase(folder.find_last_of('/') + 1);
        else if (folder.empty() || folder.back() != '/')
          folder += '/';
        text = folder + "\n" + t(zpfm_strerror(made));
      }
      break;
    case ZPF_TARGET_ARCHIVE:
    case ZPF_TARGET_OTHER_PANEL:
      break;
    default:
      text = t(ZPF_TEXT("Operation is not supported."));
    }
    return zpf::copyText(text, out, capacity);
  });
}

extern "C" int64_t zpf_transfer_move_out_text(const ZpfOperationIdentity *source, const char *archive,
                                              int64_t move, int64_t count, int64_t part, ZpfTextLookup lookup,
                                              void *user, char *out, int64_t capacity) {
  if (capacity < 0 || (!out && capacity) || part < 0 || part > 1 || count < 0)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    if (!move || (!source && !archive))
      return zpf::copyText("", out, capacity);
    const zpf::Text t{lookup, user};
    if (part == 0)
      return zpf::copyText(t(ZPF_TEXT("Move from Archive")), out, capacity);
    // The archive file that changes; a nested level's outer file.
    const char *physical = archive;
    if (source &&
        (zpf_operation_identity_get(source, ZPF_OPERATION_IDENTITY_PHYSICAL, &physical) != ZPFM_OK ||
         !physical))
      return ZPFM_ERR_INVALID_ARG;
    std::string text =
        t(ZPF_TEXT("Move %1 selected item(s) out of the archive? They will be removed from %2."),
          std::to_string(count).c_str());
    const auto at = text.find("%2");
    if (at != std::string::npos)
      text.replace(at, 2, physical);
    return zpf::copyText(text, out, capacity);
  });
}

extern "C" int64_t zpf_transfer_sources_check(const char *const *paths, int64_t count, int64_t *index,
                                              int64_t *error) {
  if (!paths || count < 1)
    return ZPFM_ERR_INVALID_ARG;
  for (int64_t i = 0; i < count; ++i)
    if (!paths[i])
      return ZPFM_ERR_INVALID_ARG;
  auto refuse = [&](int64_t reason, int64_t at, int64_t errnum = 0) {
    if (index)
      *index = at;
    if (error)
      *error = errnum;
    return reason;
  };
  return zpf::entry([&]() -> int64_t {
    std::set<std::string> seen, names;
    for (int64_t i = 0; i < count; ++i) {
      const std::string path = paths[i];
      // Absolute, with no "." or ".." component and a name at its end: never
      // cleaned lexically, which would name another file than the kernel
      // finds through a link.
      const int64_t named =
          zpf_name_check(path.c_str(), static_cast<int64_t>(path.size()), ZPF_NAME_ABSOLUTE);
      if (named < 0)
        return named;
      if (named != 0 || path.back() == '/')
        return refuse(ZPF_SOURCES_INVALID, i);
      struct stat st{};
      if (zpf::os::lstat(path.c_str(), &st)) {
        // A path that has gone is kept: the copy lists it, as upstream's.
        if (errno != ENOENT)
          return refuse(ZPF_SOURCES_UNREADABLE, i, errno);
      }
      // A named pipe, device or socket is kept: the copy lists it and leaves
      // it out.
      if (!seen.insert(path).second)
        return refuse(ZPF_SOURCES_DUPLICATE, i);
      // Each is copied under its own name.
      if (!names.insert(path.substr(path.find_last_of('/') + 1)).second)
        return refuse(ZPF_SOURCES_SAME_NAME, i);
    }
    // A folder with another path inside it: the move of one would take the
    // other (zpf_names_topmost, O(n log n)).
    std::vector<int64_t> kept(static_cast<size_t>(count), 1);
    if (const int64_t top = zpf_names_topmost(paths, count, kept.data()); top < 0)
      return top;
    for (int64_t i = 0; i < count; ++i)
      if (!kept[static_cast<size_t>(i)])
        return refuse(ZPF_SOURCES_OVERLAP, i);
    return refuse(ZPF_SOURCES_OK, -1);
  });
}

extern "C" int64_t zpf_transfer_sources_text(int64_t reason, const char *path, int64_t error,
                                             ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::string why;
    switch (reason) {
    case ZPF_SOURCES_OK:
      return zpf::copyText("", out, capacity);
    case ZPF_SOURCES_INVALID:
      why = t(ZPF_TEXT("Invalid local file URL"));
      break;
    case ZPF_SOURCES_SPECIAL:
      why = t(ZPF_TEXT(
          "Only local files, directories and symbolic links are supported; special files are unavailable"));
      break;
    case ZPF_SOURCES_DUPLICATE:
      why = t(ZPF_TEXT("Duplicate source URL"));
      break;
    case ZPF_SOURCES_SAME_NAME:
      why = t(ZPF_TEXT("Two sources have the same destination name. Transfer separately."));
      break;
    case ZPF_SOURCES_OVERLAP:
      why = t(ZPF_TEXT("Overlapping source directories"));
      break;
    case ZPF_SOURCES_UNREADABLE:
      why = zpf::error_text(static_cast<int>(error), t);
      break;
    default:
      return ZPFM_ERR_INVALID_ARG;
    }
    const std::string item = path ? path : "";
    return zpf::copyText(item.empty() ? why : item + "\n" + why, out, capacity);
  });
}

extern "C" int64_t zpf_transfer_same_volume(const char *const *paths, int64_t count,
                                            const char *destination) {
  if (!paths || count < 1 || !destination)
    return 0;
  struct stat target{};
  if (zpf::os::stat(destination, &target))
    return 0;
  for (int64_t i = 0; i < count; ++i) {
    // The item itself (a link as a link), as the system moves it.
    struct stat item{};
    if (!paths[i] || zpf::os::lstat(paths[i], &item) || item.st_dev != target.st_dev)
      return 0;
  }
  return 1;
}

extern "C" int64_t zpf_transfer_drop_text(const char *folder, int64_t part, ZpfTextLookup lookup, void *user,
                                          char *out, int64_t capacity) {
  if (!folder || part < 0 || part > 1 || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    if (part == 0)
      return zpf::copyText(t(ZPF_TEXT("Confirm File Copy")), out, capacity);
    // The panel's folder prefix, with its trailing separator, as upstream
    // shows _currentFolderPrefix.
    std::string where = folder;
    if (where.empty() || where.back() != '/')
      where += '/';
    return zpf::copyText(t(ZPF_TEXT("Copy to:")) + "\n" + where + "\n" +
                             t(ZPF_TEXT("Are you sure you want to copy files to archive")) + " ?",
                         out, capacity);
  });
}

extern "C" int64_t zpf_archive_drag_compatibility(void) {
  ZpfmSetting setting{};
  const auto rc = zpfm_settings_get("FM/ArchiveDragCompatibility", ZPFM_SETTING_BOOL, &setting, nullptr, 0);
  int64_t on = 0;
  zpf_option_number("FM/ArchiveDragCompatibility", rc, setting.number, 0, &on);
  return on != 0 ? 1 : 0;
}
