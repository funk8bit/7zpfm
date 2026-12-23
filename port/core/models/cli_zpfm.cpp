// The product's command line, shared by every frontend (port/abi/launch/zpfm_cli.h).
#include "../os/os_edge.hpp"
#include "../../abi/launch/zpfm_cli.h"
#include "../../specs/desktop_spec.h"
#include "../../abi/launch/zpfm_open_safety.h"
#include "text.hpp"
#include "../os/system_result.hpp"
#include <climits>
#include <iterator>
#include <new>
#include <cstring>
#include <set>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace {
bool is(const char *a, const char *b) {
  return std::strcmp(a, b) == 0;
}
void refuse(ZpfCli *out, int64_t error, int64_t argument) {
  out->error = error;
  out->argument = argument;
}
// A path's parts as given, its "." and ".." parts and empty ones cleaned
// away, each with where it starts in the path.
struct Part {
  std::string name;
  size_t at;
};
std::vector<Part> parts(const char *path) {
  std::vector<Part> out;
  std::string part;
  size_t start = 0;
  for (size_t i = 0;; ++i) {
    if (path[i] && path[i] != '/') {
      if (part.empty())
        start = i;
      part += path[i];
      continue;
    }
    if (part == "..") {
      if (!out.empty())
        out.pop_back();
    } else if (!part.empty() && part != ".")
      out.push_back({part, start});
    part.clear();
    if (!path[i])
      return out;
  }
}
// The item a path names as taken lexically, not one a ".." after a link
// would reach, and the folder it is in; no item for a path that names none.
struct Named {
  std::vector<Part> parts;
  std::string parent, item;
};
Named named(const char *path) {
  Named n{parts(path), {}, {}};
  for (size_t k = 0; k + 1 < n.parts.size(); ++k)
    n.parent += "/" + n.parts[k].name;
  if (n.parent.empty())
    n.parent = "/";
  if (!n.parts.empty())
    n.item = (n.parent == "/" ? "" : n.parent) + "/" + n.parts.back().name;
  return n;
}
} // namespace

extern "C" int64_t zpf_cli_abi_version(void) {
  return ZPF_CLI_ABI_VERSION;
}

extern "C" int64_t zpf_cli_parse(int64_t argc, const char *const *argv, ZpfCliOption option, void *user,
                                 ZpfCli *out) {
  if (!out || out->struct_size != static_cast<int64_t>(sizeof(ZpfCli)) || argc < 0 || (argc && !argv))
    return ZPFM_ERR_INVALID_ARG;
  for (int64_t i = 0; i < argc; ++i)
    if (!argv[i])
      return ZPFM_ERR_INVALID_ARG;
  *out = ZpfCli{sizeof(ZpfCli), ZPF_CLI_WINDOW, ZPF_CLI_OK, -1, -1, -1, -1, 0};
  int64_t modes = 0;
  for (int64_t i = 1; i < argc; ++i) {
    const char *a = argv[i];
#ifdef __linux__
    // The desktop integration's modes exist on Linux only; elsewhere they are
    // unknown arguments.
    if (is(a, "--install-dolphin-menu") || is(a, "--remove-dolphin-menu")) {
      out->mode = is(a, "--install-dolphin-menu") ? ZPF_CLI_MENU_INSTALL : ZPF_CLI_MENU_REMOVE;
      ++modes;
    } else if (is(a, "--desktop-action")) {
      out->mode = ZPF_CLI_DESKTOP_ACTION;
      ++modes;
      // The action, then "--" and at least one path, which take the rest.
      if (i + 3 >= argc || !is(argv[i + 2], "--")) {
        refuse(out, ZPF_CLI_ERR_DESKTOP_PATHS, i);
        return ZPFM_OK;
      }
      out->action = i + 1;
      out->first_path = i + 3;
      break;
    } else
#endif
        if (is(a, "--")) {
      // Desktop launchers omit %f when launched without a document.
      if (argc - i > 2) {
        refuse(out, ZPF_CLI_ERR_USAGE, i);
        return ZPFM_OK;
      }
      if (i + 1 < argc)
        out->start_path = i + 1;
      break;
    } else if (is(a, "--reset-settings")) {
      const char *scope = i + 1 < argc ? argv[++i] : "";
      out->reset_scope = is(scope, "local") ? 1 : is(scope, "shared") ? 2 : is(scope, "all") ? 3 : 0;
      if (!out->reset_scope) {
        refuse(out, ZPF_CLI_ERR_USAGE, i);
        return ZPFM_OK;
      }
      out->mode = ZPF_CLI_RESET;
      ++modes;
    } else if (is(a, "--version")) {
      out->mode = ZPF_CLI_VERSION;
      ++modes;
    } else if (is(a, "--help") || is(a, "-h")) {
      out->mode = ZPF_CLI_HELP;
      return ZPFM_OK;
    } else {
      int64_t mode = 0, taken = 0;
      // A frontend's callback may throw; nothing crosses this C interface.
      const int64_t called = zpf::entry([&]() -> int64_t {
        taken = option ? option(user, argc, argv, i, &mode) : 0;
        return ZPFM_OK;
      });
      if (called != ZPFM_OK)
        return called;
      if (taken < 0) {
        refuse(out, ZPF_CLI_ERR_OPTION, i);
        return ZPFM_OK;
      }
      if (taken > 0) {
        if (taken > argc - i)
          return ZPFM_ERR_INVALID_ARG;
        i += taken - 1;
        modes += mode ? 1 : 0;
      } else if (a[0] != '-' && out->start_path < 0 && i + 1 == argc)
        // A bare path, as upstream's file manager takes one; "--" guards one
        // that starts with '-'.
        out->start_path = i;
      else {
        refuse(out, ZPF_CLI_ERR_UNKNOWN, i);
        return ZPFM_OK;
      }
    }
  }
  if (modes > 1)
    refuse(out, ZPF_CLI_ERR_MODES, -1);
  return ZPFM_OK;
}

extern "C" int64_t zpf_cli_usage_text(ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::string text = t(ZPF_TEXT(
        "usage: 7zpfm [[--] PATH]\n       PATH : a folder, or an archive to open; a missing tail opens the nearest folder\n       --version : print the 7zpfm and engine versions and archive format count\n"));
    text += t(ZPF_TEXT("       --help | -h : print this usage text\n"));
#ifdef __linux__
    text += t(ZPF_TEXT(
        "       --desktop-action open|add|quick_7z|quick_zip|extract|here|extract_to|test -- PATH...\n       Desktop selections must be absolute local paths.\n       --install-dolphin-menu | --remove-dolphin-menu : explicit current-user registration\n"));
#endif
    text += t(ZPF_TEXT(
        "       --reset-settings local|shared|all : delete selected user settings and exit\n       Close all other instances first. Local = machine-dependent user state;\n       shared = portable preferences (no sync). Does not alter system settings.\n"));
    return zpf::copyText(text, out, capacity);
  });
}

extern "C" int64_t zpf_cli_text(const ZpfCli *cli, const char *const *argv, ZpfTextLookup lookup, void *user,
                                char *out, int64_t capacity) {
  if (!cli || cli->struct_size != static_cast<int64_t>(sizeof(ZpfCli)) || capacity < 0 ||
      (!out && capacity) ||
      (cli->error == ZPF_CLI_ERR_UNKNOWN && (!argv || cli->argument < 1 || !argv[cli->argument])))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::string text;
    // The program's name is not translated.
    switch (cli->error) {
    case ZPF_CLI_OK:
    case ZPF_CLI_ERR_OPTION:
      break;
    case ZPF_CLI_ERR_UNKNOWN:
      // The command line is the system's bytes: said as text.
      text =
          "7zpfm: " + t(ZPF_TEXT("unknown argument '%1'"), zpf::os::text(argv[cli->argument]).c_str()) + "\n";
      break;
    case ZPF_CLI_ERR_MODES:
      text = "7zpfm: " + t(ZPF_TEXT("modes are mutually exclusive")) + "\n";
      break;
    case ZPF_CLI_ERR_DESKTOP_PATHS:
      text = "7zpfm: " + t(ZPF_TEXT("desktop action requires -- followed by local paths")) + "\n";
      break;
    case ZPF_CLI_ERR_USAGE:
      break;
    default:
      return ZPFM_ERR_INVALID_ARG;
    }
    if (cli->error == ZPF_CLI_ERR_UNKNOWN || cli->error == ZPF_CLI_ERR_USAGE) {
      std::string usage(4096, '\0');
      const auto n = zpf_cli_usage_text(lookup, user, usage.data(), static_cast<int64_t>(usage.size()));
      if (n < 0)
        return n;
      if (n > static_cast<int64_t>(usage.size())) {
        usage.resize(static_cast<size_t>(n));
        if (zpf_cli_usage_text(lookup, user, usage.data(), n) != n)
          return ZPFM_ERR_INTERNAL;
      }
      text += usage.c_str();
    }
    return zpf::copyText(text, out, capacity);
  });
}

extern "C" int64_t zpf_cli_desktop_selection(const char *action, const char *const *paths, int64_t count,
                                             int64_t *keep, int64_t *index, char *folder, int64_t capacity) {
  if (!action || count < 0 || (count && (!paths || !keep)) || !index || !folder || capacity < 1)
    return ZPFM_ERR_INVALID_ARG;
  for (int64_t i = 0; i < count; ++i)
    if (!paths[i])
      return ZPFM_ERR_INVALID_ARG;
  *index = -1;
  *folder = 0;
  bool known = false;
  for (const auto &known_action : zpf_desktop::actions)
    known = known || is(action, known_action.name);
  if (!known)
    return ZPF_CLI_SELECTION_UNKNOWN;
  return zpf::entry([&]() -> int64_t {
    // Extract and Test leave out what has gone, as upstream's do: the item
    // checked below, where the path names one.
    int64_t kept = 0;
    for (int64_t i = 0; i < count; ++i) {
      const auto item = paths[i][0] == '/' ? named(paths[i]).item : std::string();
      keep[i] = zpf_desktop_selection_keeps(action, item.empty() ? paths[i] : item.c_str()) > 0 ? 1 : 0;
      kept += keep[i];
    }
    if (!kept && count)
      return ZPF_CLI_SELECTION_GONE;
    if (!kept || (is(action, "open") && kept != 1))
      return ZPF_CLI_SELECTION_COUNT;
    std::string shared;
    std::set<std::string> names;
    // Items of several folders go to the action's plan as upstream's shell
    // extension hands them to CompressFiles, ExtractArchives and TestArchives
    // (ITEMS); Add also takes one named twice, which the others refuse, as
    // upstream's ExtractGroupCommand refuses an archive path given twice.
    const bool adds = is(action, "add") || is(action, "quick_7z") || is(action, "quick_zip");
    bool several = false;
    std::string above;
    for (int64_t i = 0; i < count; ++i) {
      if (!keep[i])
        continue;
      struct stat st{};
      const auto [items, parent, item] = named(paths[i]);
      const auto there = items.empty() ? zpf::os::Presence{zpf::os::Presence::Absent, ENOENT}
                                       : zpf::os::presence(item.c_str(), false, &st);
      // One that cannot be examined gives its reason; one that is not there,
      // or not a local path, is refused as such.
      if (paths[i][0] == '/' && there.kind == zpf::os::Presence::Failed) {
        *index = i;
        return zpf::read_result(there.error);
      }
      if (paths[i][0] != '/' || there.kind != zpf::os::Presence::There) {
        *index = i;
        return ZPF_CLI_SELECTION_NOT_LOCAL;
      }
      // Add lists a special file and leaves it out; the others open archives,
      // which are regular files.
      if (!adds && !S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode) && !S_ISLNK(st.st_mode)) {
        *index = i;
        return ZPF_CLI_SELECTION_SPECIAL;
      }
      // Upstream offers Open for one item that is not a folder (ContextMenu.cpp).
      struct stat target{};
      if (is(action, "open") && zpf::os::stat(item.c_str(), &target) == 0 && S_ISDIR(target.st_mode))
        return ZPF_CLI_SELECTION_COUNT;
      if (shared.empty())
        shared = above = parent;
      const bool twice = !names.insert(parent + "/" + items.back().name).second;
      if (twice && !adds) {
        *index = i;
        return ZPF_CLI_SELECTION_TWICE;
      }
      several = several || twice || parent != shared;
      keep[i] = static_cast<int64_t>(items.back().at) + 1;
      // Test's items are named below the folder above them all.
      if (is(action, "test"))
        while (above != "/" && parent != above && parent.compare(0, above.size() + 1, above + "/") != 0)
          above = above.rfind('/') ? above.substr(0, above.rfind('/')) : "/";
    }
    if (is(action, "test") && several)
      shared = above;
    if (static_cast<int64_t>(shared.size()) >= capacity)
      return ZPFM_ERR_NAME_TOO_LONG;
    std::memcpy(folder, shared.c_str(), shared.size() + 1);
    return several ? ZPF_CLI_SELECTION_ITEMS : ZPF_CLI_SELECTION_OK;
  });
}

extern "C" int64_t zpf_cli_desktop_item(const char *path, char *out, int64_t capacity) {
  if (!path || path[0] != '/' || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const auto item = named(path).item;
    return zpf::copyText(item.empty() ? std::string("/") : item, out, capacity);
  });
}

extern "C" int64_t zpf_cli_selection_text(int64_t refusal, const char *path, ZpfTextLookup lookup, void *user,
                                          char *out, int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    const char *named = path ? path : "";
    switch (refusal) {
    case ZPF_CLI_SELECTION_UNKNOWN:
      return zpf::copyText(t(ZPF_TEXT("Unknown desktop operation.")), out, capacity);
    case ZPF_CLI_SELECTION_GONE:
      return zpf::copyText(t(ZPF_TEXT("Cannot find archive")), out, capacity);
    case ZPF_CLI_SELECTION_COUNT:
      return zpf::copyText(t(ZPF_TEXT("Select files for this operation (Open requires one archive).")), out,
                           capacity);
    case ZPF_CLI_SELECTION_NOT_LOCAL:
      return zpf::copyText(t(ZPF_TEXT("Selection is not an existing local path: %1"), named), out, capacity);
    case ZPF_CLI_SELECTION_TWICE:
      return zpf::copyText(t(ZPF_TEXT("Duplicate selection: %1"), named), out, capacity);
    case ZPF_CLI_SELECTION_SPECIAL:
      // The item, then why, in the words of a paste's refusal.
      return zpf::copyText(
          std::string(named) + "\n" +
              t(ZPF_TEXT(
                  "Only local files, directories and symbolic links are supported; special files are unavailable")),
          out, capacity);
    default:
      return ZPFM_ERR_INVALID_ARG;
    }
  });
}

extern "C" const char *zpf_desktop_archive_type(int64_t index) {
  return index >= 0 && size_t(index) < std::size(zpf_desktop::archives) ? zpf_desktop::archives[index].mime
                                                                        : nullptr;
}

extern "C" const char *zpf_desktop_archive_extension(int64_t index) {
  return index >= 0 && size_t(index) < std::size(zpf_desktop::archives)
             ? zpf_desktop::archives[index].extension
             : nullptr;
}

extern "C" const char *zpf_desktop_archive_uti(int64_t index) {
  return index >= 0 && size_t(index) < std::size(zpf_desktop::archives) ? zpf_desktop::archives[index].uti
                                                                        : nullptr;
}

extern "C" int64_t zpf_desktop_archive_disk(int64_t index) {
  return index >= 0 && size_t(index) < std::size(zpf_desktop::archives) ? zpf_desktop::archives[index].disk
                                                                        : ZPFM_ERR_INVALID_ARG;
}

extern "C" const char *zpf_desktop_archive_type_for(const char *extension) {
  if (extension)
    for (const auto &a : zpf_desktop::archives)
      if (!std::strcmp(a.extension, extension))
        return a.mime;
  return nullptr;
}
