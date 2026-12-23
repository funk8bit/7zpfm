// 7zpfm on the Linux desktop (port/abi/linux/zpfm_linux_desktop.h).
#include "os_edge.hpp"
#include "../../abi/linux/zpfm_linux_desktop.h"
#include "../../abi/linux/zpfm_linux_process.h"
#include "../../abi/launch/zpfm_external.h"
#include "../models/compress_caps.hpp"
#include "linux_paths.hpp"
#include "system_result.hpp"
#include "../models/text.hpp"
#include "../../specs/desktop_spec.h"
#include "../../abi/commands/zpfm_command_gate.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <new>
#include <pwd.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {
// Types a desktop open asks about: executables, shell scripts, desktop
// launchers and interpreters' scripts, by content and name.
const char *const kLaunchers[] = {"application/x-executable",
                                  "application/x-pie-executable",
                                  "application/x-sharedlib",
                                  "application/x-shellscript",
                                  "application/x-desktop",
                                  "application/x-ms-dos-executable",
                                  "application/x-msdownload",
                                  "application/x-msi",
                                  "application/vnd.appimage",
                                  "application/x-appimage",
                                  "application/x-java-archive",
                                  "application/x-perl",
                                  "text/x-python",
                                  "text/x-python3",
                                  "application/x-ruby"};
// The archive types of every platform (specs/desktop_spec.h).
constexpr const auto &kArchives = zpf_desktop::archives;
const char *const kMenus[] = {"7zpfm.desktop", "7zpfm-add.desktop", "7zpfm-extract.desktop"};
// The types 7zpfm declares itself, for the extensions the shared MIME
// database has none for, and the package that declares them.
const std::string kOwnType = "application/x-7zpfm-";
const char *const kPackage = "mime/packages/" ZPF_DESKTOP_ID ".xml";
const char *const kDefaults = "[Default Applications]";

struct Failure {
  int64_t result = ZPFM_OK;
  std::string text;
  explicit operator bool() const { return result != ZPFM_OK; }
};
int64_t report(const Failure &f, char *message, int64_t cap) {
  if (f && message && cap)
    zpf::copyText(f.text, message, cap);
  return f.result;
}
// "<what>" then "<reason> : <path>" on a line of its own.
Failure failed(const zpf::Text &t, const char *what, int error, const std::string &path,
               int64_t result = ZPFM_ERR_WRITE) {
  return {zpf::system_result(result, error), t(what) + "\n" + zpf::error_text(error, t) + " : " + path};
}
// Every type of the archive types and their aliases, once each.
std::string archiveTypes() {
  std::string out;
  const auto add = [&](const std::string &type) {
    if (!type.empty() && (";" + out).find(";" + type + ";") == std::string::npos)
      out += type + ";";
  };
  for (const auto &a : kArchives) {
    add(a.mime);
    const std::string aliases = a.aliases;
    for (size_t at = 0; at < aliases.size();) {
      const size_t end = aliases.find(';', at);
      add(aliases.substr(at, end - at));
      at = end == std::string::npos ? aliases.size() : end + 1;
    }
  }
  return out;
}
std::string lower(std::string text) {
  for (auto &c : text)
    if (c >= 'A' && c <= 'Z')
      c = char(c - 'A' + 'a');
  return text;
}
// The lines of text, without their line ends.
std::vector<std::string> lines(const std::string &text) {
  std::vector<std::string> out;
  for (size_t at = 0; at < text.size();) {
    size_t end = text.find('\n', at);
    if (end == std::string::npos)
      end = text.size();
    std::string line = text.substr(at, end - at);
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    out.push_back(line);
    at = end + 1;
  }
  return out;
}
// The data folders the shared MIME database is read from, the user's first
// ($XDG_DATA_DIRS, else /usr/local/share and /usr/share; relative ones left
// out, as the specification says).
std::vector<std::string> dataFolders() {
  std::vector<std::string> out;
  const std::string home = zpf::data_home();
  if (!home.empty())
    out.push_back(home);
  std::string list;
  if (!zpf::os::getenv("XDG_DATA_DIRS", list) || list.empty())
    list = "/usr/local/share:/usr/share";
  for (size_t at = 0; at <= list.size();) {
    size_t end = list.find(':', at);
    if (end == std::string::npos)
      end = list.size();
    std::string folder = list.substr(at, end - at);
    while (folder.size() > 1 && folder.back() == '/')
      folder.pop_back();
    if (!folder.empty() && folder[0] == '/')
      out.push_back(folder);
    at = end + 1;
  }
  return out;
}
// path read whole into text; one that is not there is empty. A file that
// cannot be read is named, with the reason.
Failure readText(const zpf::Text &t, const std::string &path, std::string &text) {
  text.clear();
  if (zpf::read_whole_file(path.c_str(), text, size_t(16) << 20, O_NONBLOCK))
    return {};
  const int e = errno;
  text.clear();
  if (e == ENOENT || e == ENOTDIR)
    return {};
  if (e == ENOMEM)
    throw std::bad_alloc();
  return {zpf::system_result(ZPFM_ERR_READ, e),
          t(ZPF_TEXT("Cannot read %1"), path.c_str()) + ": " + zpf::error_text(e, t)};
}
// The types the shared MIME database gives files named *.extension: those of
// the heaviest globs "*.EXT" in mime/globs2 of the data folders (lines
// "weight:type:glob[:flags]"; ASCII case ignored unless the flags say "cs"),
// in the order found. A type's globs in the folders after one that gives it
// __NOGLOBS__ are left out, as the specification says, and so are 7zpfm's own
// types. Empty when there is none.
std::vector<std::string> systemTypes(const std::vector<std::string> &globs, const std::string &extension) {
  std::vector<std::string> types, blocked;
  long best = -1;
  const std::string wanted = "*." + extension;
  const auto has = [](const std::vector<std::string> &list, const std::string &item) {
    for (const auto &each : list)
      if (each == item)
        return true;
    return false;
  };
  for (const auto &text : globs) {
    std::vector<std::string> blocking;
    for (const auto &line : lines(text)) {
      if (line.empty() || line[0] == '#')
        continue;
      const size_t first = line.find(':'),
                   second = first == std::string::npos ? first : line.find(':', first + 1);
      if (second == std::string::npos)
        continue;
      const size_t third = line.find(':', second + 1);
      const std::string glob =
          line.substr(second + 1, third == std::string::npos ? std::string::npos : third - second - 1);
      const std::string found = line.substr(first + 1, second - first - 1);
      if (glob == "__NOGLOBS__") {
        blocking.push_back(found);
        continue;
      }
      const std::string flags =
          third == std::string::npos
              ? std::string()
              : "," + line.substr(third + 1, line.find(':', third + 1) - third - 1) + ",";
      const bool exact = flags.find(",cs,") != std::string::npos;
      if ((exact ? glob != wanted : lower(glob) != lower(wanted)) ||
          found.compare(0, kOwnType.size(), kOwnType) == 0 || has(blocked, found))
        continue;
      char *end = nullptr;
      const long weight = std::strtol(line.c_str(), &end, 10);
      if (end != line.c_str() + first || first == 0 || weight < best)
        continue;
      if (weight > best)
        types.clear();
      best = weight;
      if (!has(types, found))
        types.push_back(found);
    }
    blocked.insert(blocked.end(), blocking.begin(), blocking.end());
  }
  return types;
}
// Whether type is one of the row's: its own or one of its aliases.
bool rowAccepts(const zpf_desktop::Archive &row, const std::string &type) {
  return type == row.mime || (";" + std::string(row.aliases)).find(";" + type + ";") != std::string::npos;
}
// The user's mimeapps.list in the configuration folder, the file xdg-mime
// writes.
std::string mimeappsPath() {
  const std::string config = zpf::config_home();
  return config.empty() ? config : config + "/mimeapps.list";
}
// The first desktop file id of type's entry in [Default Applications] of
// text; empty when there is none.
std::string defaultFor(const std::string &text, const std::string &type) {
  bool inDefaults = false;
  for (const auto &line : lines(text)) {
    if (!line.empty() && line[0] == '[') {
      inDefaults = line == kDefaults;
      continue;
    }
    const size_t equals = line.find('=');
    if (!inDefaults || equals == std::string::npos || lower(line.substr(0, equals)) != lower(type))
      continue;
    const std::string value = line.substr(equals + 1);
    return value.substr(0, value.find(';'));
  }
  return {};
}
// A desktop file id as xdg-mime takes one: letters, digits, '_', '-' and '.',
// ending in ".desktop".
bool desktopId(const char *id) {
  const std::string text = id ? id : "";
  if (text.size() <= 8 || text.compare(text.size() - 8, 8, ".desktop"))
    return false;
  for (const unsigned char c : text)
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
          c == '-' || c == '.'))
      return false;
  return true;
}
// The executable in Exec: as it is when it needs no quotes (older xdg-mime
// query implementations do not unquote Exec), else quoted, with the Desktop
// Entry string escapes and then Exec's reserved characters escaped; a line
// end or a tab in the path is the string escape for it (\n, \r, \t), which
// the entry's reader turns back inside the quotes, so Exec stays one line.
std::string execPath(const std::string &path) {
  bool plain = !path.empty();
  for (const unsigned char c : path)
    plain = plain && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                      c == '_' || c == '.' || c == '/' || c == '-');
  if (plain)
    return path;
  std::string out = "\"";
  for (const char c : path)
    if (c == '\\')
      out += "\\\\\\\\";
    else if (c == '"' || c == '`' || c == '$')
      out += std::string("\\\\") + c;
    else if (c == '%')
      out += "%%";
    else if (c == '\n')
      out += "\\n";
    else if (c == '\r')
      out += "\\r";
    else if (c == '\t')
      out += "\\t";
    else
      out += c;
  return out + "\"";
}
// The missing folders of path made (0777 less the umask), through links:
// the user's own data folder. No path is no home folder, as save says it.
Failure folders(const zpf::Text &t, const std::string &path, const char *what) {
  if (path.empty())
    return failed(t, what, ENOENT, "$HOME");
  std::string made;
  size_t at = 1;
  while (at <= path.size()) {
    const size_t end = path.find('/', at);
    made = path.substr(0, end == std::string::npos ? path.size() : end);
    struct stat st{};
    if (zpf::os::mkdir(made.c_str(), 0777) && errno != EEXIST)
      return failed(t, what, errno, made);
    if (zpf::os::stat(made.c_str(), &st))
      return failed(t, what, errno, made);
    if (!S_ISDIR(st.st_mode))
      return failed(t, what, ENOTDIR, made);
    if (end == std::string::npos)
      break;
    at = end + 1;
  }
  return {};
}
bool writeAll(int fd, const void *data, size_t size) {
  const char *p = static_cast<const char *>(data);
  while (size) {
    const ssize_t n = ::write(fd, p, size);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0) {
      if (!n)
        errno = EIO;
      return false;
    }
    p += n;
    size -= size_t(n);
  }
  return true;
}
// "Cannot write %1: %2": the path, then the reason, put in one pass so that
// neither is read as a placeholder.
Failure cannotWrite(const zpf::Text &t, const std::string &path, int error, const std::string &reason) {
  const std::string words = t(ZPF_TEXT("Cannot write %1: %2"));
  std::string text;
  for (size_t i = 0; i < words.size(); ++i)
    if (words[i] == '%' && i + 1 < words.size() && (words[i + 1] == '1' || words[i + 1] == '2'))
      text += words[++i] == '1' ? path : reason;
    else
      text += words[i];
  return Failure{zpf::write_result(error), text};
}
// A desktop file holds UTF-8, so Exec cannot name an executable whose path is
// not UTF-8 (its text holds an escape character, os_edge.hpp), and a string
// of a Desktop Entry has an escape for a line end and a tab but for no other
// control character: the file is not written, and says so, rather than name
// another program.
Failure unnamable(const zpf::Text &t, const std::string &relative, const char *executable) {
  // relative names the file in the data folder; with no data folder nothing
  // is written either, said as save says it.
  const std::string home = zpf::data_home();
  if (home.empty())
    return failed(t, ZPF_TEXT("Cannot create desktop integration directory."), ENOENT, "$HOME");
  const std::string file = home + "/" + relative;
  if (zpf::os::native(executable) != executable)
    return cannotWrite(t, file, EILSEQ, zpf::error_text(EILSEQ, t) + " : " + executable);
  for (const char *at = executable; *at; ++at)
    if (const unsigned char c = *at; (c < 0x20 && c != '\n' && c != '\r' && c != '\t') || c == 0x7F)
      return cannotWrite(t, file, EINVAL, zpf::error_text(EINVAL, t) + " : " + executable);
  return {};
}
// path written whole beside it and renamed over it, with mode.
Failure saveAt(const zpf::Text &t, const std::string &path, const void *data, size_t size, mode_t mode) {
  auto cannot = [&](int error) {
    return cannotWrite(t, path, error, zpf::error_text(error, t));
  };
  std::string temporary = path + ".XXXXXX";
  const int fd = zpf::os::mkostemp(temporary, O_CLOEXEC);
  if (fd < 0)
    return cannot(errno);
  const bool written = writeAll(fd, data, size) && !::fchmod(fd, mode) && !::fsync(fd);
  int e = written ? 0 : errno;
  if (::close(fd) && written)
    e = errno;
  if (!e && zpf::os::rename(temporary.c_str(), path.c_str()))
    e = errno;
  if (e) {
    zpf::os::unlink(temporary.c_str());
    return cannot(e);
  }
  return {};
}
// relative in the data folder, its folders made first, saved as saveAt does.
Failure save(const zpf::Text &t, const std::string &relative, const void *data, size_t size, mode_t mode) {
  const std::string home = zpf::data_home();
  if (home.empty())
    return failed(t, ZPF_TEXT("Cannot create desktop integration directory."), ENOENT, "$HOME");
  const std::string path = home + "/" + relative;
  if (auto f = folders(t, path.substr(0, path.rfind('/')),
                       ZPF_TEXT("Cannot create desktop integration directory.")))
    return f;
  return saveAt(t, path, data, size, mode);
}
Failure registerApplication(const char *executable, const ZpfDesktopIcon *icons, int64_t count,
                            const zpf::Text &t) {
  // An executable the entry cannot name: nothing is written, the icons
  // included.
  if (auto f = unnamable(t, "applications/" ZPF_DESKTOP_ID ".desktop", executable))
    return f;
  for (int64_t i = 0; i < count; ++i) {
    const std::string size = std::to_string(icons[i].size);
    if (auto f = save(t, "icons/hicolor/" + size + "x" + size + "/apps/" ZPF_DESKTOP_ID ".png", icons[i].data,
                      size_t(icons[i].bytes), 0644))
      return f;
  }
  const std::string entry =
      "[Desktop Entry]\nType=Application\nName=7zpfm\nIcon=" ZPF_DESKTOP_ID "\nExec=" + execPath(executable) +
      " -- %f\nTerminal=false\nCategories=Utility;Archiving;\nMimeType=" + archiveTypes() + "\n";
  return save(t, "applications/" ZPF_DESKTOP_ID ".desktop", entry.data(), entry.size(), 0644);
}
// Runs program (found on search) with arguments, given 10 seconds.
Failure run(const char *name, const std::vector<const char *> &arguments, const char *search,
            const zpf::Text &t) {
  char program[PATH_MAX + 1] = {};
  const auto found = zpf_command_program(name, search ? search : "", program, sizeof program);
  if (found < 0 && found != ZPFM_ERR_NOT_FOUND)
    return {found, std::string(name) + ": " + zpf::error_text(ENOMEM, t)};
  if (found <= 0)
    return {ZPFM_ERR_NOT_FOUND, std::string(name) + ": " + zpf::error_text(ENOENT, t)};
  if (found > int64_t(sizeof program))
    return {ZPFM_ERR_NAME_TOO_LONG, std::string(name) + ": " + zpf::error_text(ENAMETOOLONG, t)};
  std::vector<const char *> argv{name};
  argv.insert(argv.end(), arguments.begin(), arguments.end());
  ZpfProcess *process = nullptr;
  int64_t error = 0;
  const auto started = zpf_process_start(program, argv.data(), int64_t(argv.size()), nullptr,
                                         ZPF_PROCESS_KEEP_OUTPUT, &process, &error);
  if (started != ZPFM_OK)
    return {started, std::string(name) + ": " + (error ? zpf::error_text(int(error), t) : std::string())};
  struct Free {
    ZpfProcess *p;
    ~Free() { zpf_process_free(p); }
  } held{process};
  int64_t status = 0;
  const auto waited = zpf_process_wait(process, 10000, &status);
  if (waited < 0) {
    char why[256] = {};
    zpf_result_text(waited, t.lookup, t.user, why, sizeof why);
    return {waited, std::string(name) + ": " + why};
  }
  if (waited == 0) {
    zpf_process_kill(process);
    return {ZPFM_ERR_ABORTED, t(ZPF_TEXT("%1: timed out"), name)};
  }
  if (status == 0)
    return {};
  char how[256] = {}, said[4097] = {};
  zpf_process_status_text(status, t.lookup, t.user, how, sizeof how);
  zpf_process_output(process, said, sizeof said);
  std::string output = said;
  while (!output.empty() && (output.back() == '\n' || output.back() == '\r'))
    output.pop_back();
  // What it was to write (the user's associations) was not written.
  return {ZPFM_ERR_WRITE, std::string(name) + ": " + how + (output.empty() ? "" : "\n" + output)};
}
// The page's words for an action, as the 7-Zip page's list writes its row
// (commands/zpfm_command_gate.h zpf_context_menu_row).
std::string actionWords(unsigned flag, const zpf::Text &t) {
  for (int64_t i = 0;; ++i) {
    int64_t bit = 0;
    const int64_t size = zpf_context_menu_row(i, &bit, t.lookup, t.user, nullptr, 0);
    if (size == ZPFM_ERR_NOT_FOUND)
      return {};
    if (size < 0)
      throw size;
    if (bit != int64_t(flag))
      continue;
    std::string text(size_t(size), '\0');
    // The words themselves: a failure here (out of memory) leaves none, and
    // no menu is saved with an empty name.
    if (const int64_t copied = zpf_context_menu_row(i, &bit, t.lookup, t.user, text.data(), size); copied < 0)
      throw copied;
    text.resize(size_t(size - 1));
    return text;
  }
}
// Dolphin's service menus as the 7-Zip page sets them: the actions whose row
// is on (flags), in a "7-Zip" submenu when cascaded, with 7zpfm's icon when
// icons; a file left with no action is removed. Each is at the top level of
// Dolphin's menu, as upstream's in Explorer's (without X-KDE-Priority, KIO
// puts them in its "Actions" submenu).
Failure menus(const char *executable, int64_t flags, bool cascaded, bool icons, const zpf::Text &t) {
  if (auto f = unnamable(t, "kio/servicemenus", executable))
    return f;
  const std::string exec = execPath(executable);
  const std::string archives = archiveTypes();
  auto menu = [&](const char *file, const std::string &mime, const std::vector<const char *> &commands,
                  bool single) -> Failure {
    std::vector<const zpf_desktop::Action *> shown;
    for (const char *command : commands)
      for (const auto &action : zpf_desktop::actions)
        if (!std::strcmp(action.name, command) && (flags & action.flag))
          shown.push_back(&action);
    if (shown.empty()) {
      const std::string home = zpf::data_home();
      const std::string path = home + "/kio/servicemenus/" + file;
      if (home.empty() || !zpf::os::unlink(path.c_str()) || errno == ENOENT)
        return {};
      const int e = errno;
      return {zpf::write_result(e),
              t(ZPF_TEXT("Cannot remove %1"), path.c_str()) + ": " + zpf::error_text(e, t)};
    }
    std::string text = "[Desktop Entry]\nType=Service\nMimeType=" + mime + "\nActions=";
    for (const auto *action : shown)
      text += std::string(action->name) + ";";
    text += "\nX-KDE-ServiceTypes=KonqPopupMenu/Plugin\nX-KDE-Protocol=file\nX-KDE-Priority=TopLevel\n";
    if (cascaded)
      text += "X-KDE-Submenu=7-Zip\n";
    if (single)
      text += "X-KDE-RequiredNumberOfUrls=1\n";
    for (const auto *action : shown) {
      // A name is one line of the Desktop Entry file.
      std::string name = actionWords(action->flag, t);
      for (auto &c : name)
        if (c == '\n' || c == '\r')
          c = ' ';
      text += std::string("\n[Desktop Action ") + action->name + "]\nName=" + name + "\n" +
              (icons ? "Icon=" ZPF_DESKTOP_ID "\n" : "") + "Exec=" + exec + " --desktop-action " +
              action->name + " -- %F\n";
    }
    // Dolphin runs a service menu only when it is executable.
    auto f = save(t, std::string("kio/servicemenus/") + file, text.data(), text.size(), 0755);
    if (f)
      f.text += "\n" + t(ZPF_TEXT("Earlier service menu files may remain in %1."),
                         (zpf::data_home() + "/kio/servicemenus").c_str());
    return f;
  };
  if (auto f = menu(kMenus[0], archives, {"open"}, true))
    return f;
  if (auto f = menu(kMenus[1], "all/all;", {"add", "quick_7z", "quick_zip"}, false))
    return f;
  return menu(kMenus[2], archives, {"extract", "here", "extract_to", "test"}, false);
}
// The System page's rows on this desktop (zpf_desktop_rows).
struct Row {
  std::string extension, type, holder;
  bool disk, usable;
};
Failure readRows(const zpf::Text &t, std::vector<Row> &rows) {
  std::vector<std::string> globs;
  for (const auto &folder : dataFolders()) {
    std::string text;
    // A folder whose globs cannot be read is left out, as the desktop's own
    // readers (GIO's xdgmime, shared-mime-info) leave it out: the rows give
    // the types the desktop gives.
    if (!readText(t, folder + "/mime/globs2", text))
      globs.push_back(std::move(text));
  }
  std::string defaults;
  const std::string mimeapps = mimeappsPath();
  if (!mimeapps.empty())
    if (auto f = readText(t, mimeapps, defaults))
      return f;
  rows.clear();
  for (const auto &a : kArchives) {
    const auto types = systemTypes(globs, a.extension);
    Row row{a.extension, kOwnType + a.extension, {}, a.disk != 0, true};
    // None: 7zpfm's own type for it. Among equal weights the content decides
    // (a .vhd may be VHDL text): usable when one of them is the row's, else
    // another kind of file's.
    if (!types.empty()) {
      row.type = types[0];
      row.usable = false;
      for (const auto &type : types)
        if (rowAccepts(a, type)) {
          row.type = type;
          row.usable = true;
          break;
        }
    }
    row.holder = defaultFor(defaults, row.type);
    rows.push_back(std::move(row));
  }
  return {};
}
// The package declaring 7zpfm's own types that it is the default of, as the
// rows say; rewritten only when it changes, and the user's MIME database then
// updated (update-mime-database on search). Removed when none is left.
Failure declareOwnTypes(const std::vector<Row> &rows, const char *search, const zpf::Text &t);
bool validIcons(const ZpfDesktopIcon *icons, int64_t count) {
  if (count < 0 || (count && !icons))
    return false;
  for (int64_t i = 0; i < count; ++i)
    if (icons[i].size < 1 || icons[i].size > 4096 || icons[i].bytes < 0 || (icons[i].bytes && !icons[i].data))
      return false;
  return true;
}
// Set while the package is not what the user's MIME database was last
// brought up to date with: the update failed and the package could not be
// put back. The next change then runs the update though the package matches.
// ponytail: held for this process only; after a restart a package left so is
// taken for one the database knows, until its types next change. A lasting
// mark would be a file beside the package, which the failure that leaves the
// package (a full disk, a folder that cannot be written) refuses as well.
std::atomic<bool> databaseBehind{false};
Failure declareOwnTypes(const std::vector<Row> &rows, const char *search, const zpf::Text &t) {
  std::string body;
  for (const auto &row : rows) {
    if (row.type.compare(0, kOwnType.size(), kOwnType) || row.holder != ZPF_DESKTOP_ID ".desktop")
      continue;
    std::string upper = row.extension;
    for (auto &c : upper)
      if (c >= 'a' && c <= 'z')
        c = char(c - 'a' + 'A');
    // The type's description, as file managers show it, in the user's words.
    std::string comment;
    for (const char c :
         row.disk ? t(ZPF_TEXT("%1 disk image"), upper.c_str()) : t(ZPF_TEXT("%1 archive"), upper.c_str()))
      comment += c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : std::string(1, c);
    body += "  <mime-type type=\"" + row.type + "\">\n    <comment>" + comment +
            "</comment>\n    <glob pattern=\"*." + row.extension + "\"/>\n  </mime-type>\n";
  }
  // No data folder: types to declare cannot be, as save says; with none to
  // declare there is no package to remove either.
  const std::string home = zpf::data_home();
  if (home.empty() && !body.empty())
    return failed(t, ZPF_TEXT("Cannot create desktop integration directory."), ENOENT, "$HOME");
  if (home.empty())
    return {};
  const std::string path = home + "/" + kPackage;
  std::string was;
  if (auto f = readText(t, path, was))
    return f;
  const std::string text = body.empty()
                               ? std::string()
                               : "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<mime-info "
                                 "xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n" +
                                     body + "</mime-info>\n";
  const auto removePackage = [&]() -> Failure {
    if (!zpf::os::unlink(path.c_str()) || errno == ENOENT)
      return {};
    const int e = errno;
    return {zpf::write_result(e),
            t(ZPF_TEXT("Cannot remove %1"), path.c_str()) + ": " + zpf::error_text(e, t)};
  };
  if (text == was) {
    if (!databaseBehind)
      return {};
  } else if (auto f = text.empty() ? removePackage() : save(t, kPackage, text.data(), text.size(), 0644))
    return f;
  const std::string database = home + "/mime";
  Failure f = run("update-mime-database", {database.c_str()}, search, t);
  if (!f) {
    databaseBehind = false;
    return f;
  }
  // The database was not brought up to date: the package goes back as it was,
  // so the next change runs update-mime-database again. One that cannot be
  // put back is said with the update's failure, and the next change runs the
  // update whatever the package holds.
  if (text != was)
    if (const auto back = was.empty() ? removePackage() : save(t, kPackage, was.data(), was.size(), 0644)) {
      databaseBehind = true;
      f.text += "\n" + back.text;
    }
  return f;
}
// type's entry taken out of [Default Applications] of the user's
// mimeapps.list, the rest of the file as it was; nothing when it has none.
Failure clearDefault(const std::string &type, const zpf::Text &t) {
  const std::string path = mimeappsPath();
  std::string text;
  if (path.empty())
    return {};
  if (auto f = readText(t, path, text))
    return f;
  std::string kept;
  bool inDefaults = false, removed = false;
  size_t at = 0;
  while (at < text.size()) {
    size_t end = text.find('\n', at);
    end = end == std::string::npos ? text.size() : end + 1;
    std::string line = text.substr(at, end - at);
    std::string bare = line;
    while (!bare.empty() && (bare.back() == '\n' || bare.back() == '\r'))
      bare.pop_back();
    if (!bare.empty() && bare[0] == '[')
      inDefaults = bare == kDefaults;
    const size_t equals = bare.find('=');
    if (inDefaults && equals != std::string::npos && lower(bare.substr(0, equals)) == lower(type))
      removed = true;
    else
      kept += line;
    at = end;
  }
  if (!removed)
    return {};
  // A linked mimeapps.list (a dotfiles folder's) is written where it leads,
  // the link kept.
  std::string target = path;
  struct stat st{};
  // One that cannot be examined is not taken for a plain file, which the
  // write would put in place of a link: why, and nothing written.
  const auto there = zpf::os::presence(path.c_str(), false, &st);
  if (there.kind == zpf::os::Presence::Failed) {
    if (there.error == ENOMEM)
      throw std::bad_alloc();
    return {zpf::system_result(ZPFM_ERR_READ, there.error),
            t(ZPF_TEXT("Cannot read %1"), path.c_str()) + ": " + zpf::error_text(there.error, t)};
  }
  if (there.kind == zpf::os::Presence::There && S_ISLNK(st.st_mode)) {
    if (zpf::os::realpath(path.c_str(), target)) {
      const int e = errno;
      if (e == ENOMEM)
        throw std::bad_alloc();
      return {zpf::system_result(ZPFM_ERR_READ, e),
              t(ZPF_TEXT("Cannot read %1"), path.c_str()) + ": " + zpf::error_text(e, t)};
    }
  }
  const mode_t mode = zpf::os::stat(target.c_str(), &st) ? 0644 : st.st_mode & 0777;
  return saveAt(t, target, kept.data(), kept.size(), mode);
}
} // namespace

struct ZpfDesktopRows {
  std::vector<Row> rows;
};

extern "C" int64_t zpf_desktop_abi_version(void) {
  return ZPF_DESKTOP_ABI_VERSION;
}

extern "C" const char *zpf_desktop_launcher_type(int64_t index) {
  return index >= 0 && index < int64_t(sizeof kLaunchers / sizeof kLaunchers[0]) ? kLaunchers[index]
                                                                                 : nullptr;
}

extern "C" int64_t zpf_desktop_register(const char *executable, const ZpfDesktopIcon *icons, int64_t count,
                                        ZpfTextLookup lookup, void *user, char *message, int64_t cap) {
  if (!executable || executable[0] != '/' || !validIcons(icons, count) || cap < 0 || (!message && cap))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    return report(registerApplication(executable, icons, count, zpf::Text{lookup, user}), message, cap);
  });
}

extern "C" int64_t zpf_desktop_rows(ZpfDesktopRows **out, ZpfTextLookup lookup, void *user, char *message,
                                    int64_t cap) {
  if (out)
    *out = nullptr;
  if (!out || cap < 0 || (!message && cap))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::unique_ptr<ZpfDesktopRows> rows(new ZpfDesktopRows);
    if (auto f = readRows(zpf::Text{lookup, user}, rows->rows))
      return report(f, message, cap);
    *out = rows.release();
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_desktop_rows_count(const ZpfDesktopRows *rows) {
  return rows ? int64_t(rows->rows.size()) : ZPFM_ERR_INVALID_ARG;
}

extern "C" int64_t zpf_desktop_rows_get(const ZpfDesktopRows *rows, int64_t index, ZpfDesktopRow *out) {
  if (!rows || !out || index < 0 || index >= int64_t(rows->rows.size()))
    return ZPFM_ERR_INVALID_ARG;
  const Row &row = rows->rows[size_t(index)];
  *out = {row.extension.c_str(), row.type.c_str(), row.usable ? 1 : 0, row.holder.c_str()};
  return ZPFM_OK;
}

extern "C" void zpf_desktop_rows_free(ZpfDesktopRows *rows) {
  delete rows;
}

extern "C" int64_t zpf_desktop_set_defaults(const char *executable, const ZpfDesktopIcon *icons,
                                            int64_t count, const ZpfDesktopChange *changes,
                                            int64_t change_count, int64_t *done, const char *search,
                                            ZpfTextLookup lookup, void *user, char *message, int64_t cap) {
  if (!executable || executable[0] != '/' || !validIcons(icons, count) || change_count < 0 ||
      (change_count && !changes) || cap < 0 || (!message && cap))
    return ZPFM_ERR_INVALID_ARG;
  if (done)
    std::fill(done, done + change_count, 0);
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::vector<Row> rows;
    if (auto f = readRows(t, rows))
      return report(f, message, cap);
    // Only a usable row's type, given to a desktop file id or cleared.
    bool ours = false;
    for (int64_t i = 0; i < change_count; ++i) {
      const char *type = changes[i].type;
      bool known = false;
      for (const auto &row : rows)
        known = known || (type && row.usable && row.type == type);
      if (!known)
        return report(
            {ZPFM_ERR_INVALID_ARG, t(ZPF_TEXT("Unsupported archive MIME type: %1"), type ? type : "")},
            message, cap);
      if (changes[i].holder && !desktopId(changes[i].holder))
        return report({ZPFM_ERR_INVALID_ARG, t(ZPF_TEXT("Not a desktop file id: %1"), changes[i].holder)},
                      message, cap);
      ours = ours || (changes[i].holder && !std::strcmp(changes[i].holder, ZPF_DESKTOP_ID ".desktop"));
    }
    if (ours)
      if (auto f = registerApplication(executable, icons, count, t))
        return report(f, message, cap);
    // xdg-mime writes the user's mimeapps.list in the configuration folder.
    const std::string config = zpf::config_home();
    if (auto f = folders(t, config, ZPF_TEXT("Cannot create user configuration directory.")))
      return report(f, message, cap);
    std::string pathList;
    if (!search && zpf::os::getenv("PATH", pathList))
      search = pathList.c_str();
    // Every change is tried and the first failure said, as upstream's
    // SystemPage OnApply; a type that failed keeps its default. Running out
    // of memory or descriptors ends it.
    Failure first;
    for (int64_t i = 0; i < change_count; ++i) {
      Failure f = changes[i].holder
                      ? run("xdg-mime", {"default", changes[i].holder, changes[i].type}, search, t)
                      : clearDefault(changes[i].type, t);
      if (!f && done)
        done[i] = 1;
      else if (f && !first)
        first = f;
      if (f.result == ZPFM_ERR_NO_MEM || f.result == ZPFM_ERR_TOO_MANY_FILES)
        return report(f, message, cap);
    }
    // 7zpfm's own types are declared while it is their default.
    if (auto f = readRows(t, rows))
      return report(first ? first : f, message, cap);
    if (auto f = declareOwnTypes(rows, search, t)) {
      f.text = t(ZPF_TEXT("%1; earlier associations may have changed."), f.text.c_str());
      return report(first ? first : f, message, cap);
    }
    return first ? report(first, message, cap) : ZPFM_OK;
  });
}

extern "C" int64_t zpf_desktop_menu_install(const char *executable, const ZpfDesktopIcon *icons,
                                            int64_t count, int64_t flags, int64_t cascaded,
                                            int64_t with_icons, ZpfTextLookup lookup, void *user,
                                            char *message, int64_t cap) {
  if (!executable || executable[0] != '/' || !validIcons(icons, count) || cap < 0 || (!message && cap))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    if (auto f = registerApplication(executable, icons, count, t))
      return report(f, message, cap);
    return report(menus(executable, flags, cascaded != 0, with_icons != 0, t), message, cap);
  });
}

extern "C" int64_t zpf_desktop_menu_installed(ZpfTextLookup lookup, void *user, char *message, int64_t cap) {
  if (cap < 0 || (!message && cap))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    const std::string home = zpf::data_home();
    if (home.empty())
      return 0;
    for (const char *name : kMenus) {
      const std::string path = home + "/kio/servicemenus/" + name;
      const auto there = zpf::os::presence(path.c_str(), false);
      if (there.kind == zpf::os::Presence::There)
        return 1;
      if (there.kind == zpf::os::Presence::Absent)
        continue;
      // A file that cannot be examined is not taken for one that is not
      // there: the menus would show off, and nothing would remove them.
      if (there.error == ENOMEM)
        throw std::bad_alloc();
      return report({zpf::system_result(ZPFM_ERR_READ, there.error),
                     t(ZPF_TEXT("Cannot read %1"), path.c_str()) + ": " + zpf::error_text(there.error, t)},
                    message, cap);
    }
    return 0;
  });
}

extern "C" int64_t zpf_desktop_menu_remove(ZpfTextLookup lookup, void *user, char *message, int64_t cap) {
  if (cap < 0 || (!message && cap))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    const std::string home = zpf::data_home();
    if (home.empty())
      return ZPFM_OK;
    Failure all;
    for (const char *name : kMenus) {
      const std::string path = home + "/kio/servicemenus/" + name;
      if (!zpf::os::unlink(path.c_str()) || errno == ENOENT)
        continue;
      const int e = errno;
      if (all.text.size())
        all.text += "\n";
      all.result = zpf::write_result(e);
      all.text += t(ZPF_TEXT("Cannot remove %1"), path.c_str()) + ": " + zpf::error_text(e, t);
    }
    return report(all, message, cap);
  });
}

extern "C" int64_t zpf_desktop_has_display(void) {
  return zpf::os::env_set("DISPLAY") || zpf::os::env_set("WAYLAND_DISPLAY") ? 1 : 0;
}

extern "C" int64_t zpf_system_user_name(char *out, int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // A lookup that fails is thrown as os_edge.hpp's user_entry throws it,
    // never taken for no name; no entry, or one without a name, is not found.
    struct passwd entry{};
    std::vector<char> buffer;
    const struct passwd *found = zpf::os::user_entry(entry, buffer);
    if (!found || !found->pw_name || !*found->pw_name)
      return ZPFM_ERR_NOT_FOUND;
    return zpf::copyText(zpf::os::text(found->pw_name), out, capacity);
  });
}

extern "C" int64_t zpf_system_ram(void) {
  return zpf::hardware_ram();
}
