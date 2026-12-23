// The user's folders by the XDG Base Directory specification, as Qt's
// QStandardPaths and GLib's g_get_user_*_dir take them: an absolute value of
// the variable, else the default under HOME (from the password database when
// HOME is not set). A relative value is ignored, as the specification says.
// Empty when there is no home folder.
#pragma once
#include "os_edge.hpp"
#include "native_io.hpp"
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <new>
#include <pwd.h>
#include <string>
#include <unistd.h>
#include <vector>

namespace zpf {
// Each folder is text (os_edge.hpp).
inline std::string home_folder() {
  if (std::string set; os::getenv("HOME", set) && !set.empty() && set[0] == '/')
    return set;
  return os::home_entry();
}
inline std::string user_folder(const char *variable, const char *fallback) {
  if (std::string set; os::getenv(variable, set) && !set.empty() && set[0] == '/')
    return set;
  const std::string home = home_folder();
  return home.empty() ? home : home + "/" + fallback;
}
inline std::string data_home() {
  return user_folder("XDG_DATA_HOME", ".local/share");
}
inline std::string config_home() {
  return user_folder("XDG_CONFIG_HOME", ".config");
}
// The user's documents folder by xdg-user-dirs, as xdg-user-dir reads
// user-dirs.dirs in the configuration folder: the last line
// XDG_DOCUMENTS_DIR="$HOME/..." or ="/..." (after any blanks; a backslash
// quotes the character after it), else Documents in the home folder. The
// file is read without waiting on a FIFO. Empty when there is no home folder.
// A file that cannot be read is as one that is not there, but out of memory
// (ENOMEM from its open or read) throws.
inline std::string documents_folder() {
  const std::string home = home_folder();
  if (home.empty())
    return home;
  std::string text, found;
  const std::string config = config_home();
  const bool read = !config.empty() &&
                    read_whole_file((config + "/user-dirs.dirs").c_str(), text, size_t(64) << 10, O_NONBLOCK);
  if (!read && !config.empty() && errno == ENOMEM)
    throw std::bad_alloc();
  if (read) {
    static const std::string key = "XDG_DOCUMENTS_DIR=\"";
    size_t start = 0;
    while (start < text.size()) {
      size_t end = text.find('\n', start);
      if (end == std::string::npos)
        end = text.size();
      while (start < end && (text[start] == ' ' || text[start] == '\t'))
        ++start;
      std::string value;
      bool closed = false;
      if (text.compare(start, key.size(), key) == 0)
        for (size_t i = start + key.size(); i < end; ++i) {
          if (text[i] == '\\' && i + 1 < end)
            value += text[++i];
          else if (text[i] == '"') {
            closed = true;
            break;
          } else
            value += text[i];
        }
      value = os::text(value); // the file holds the system's bytes
      if (closed && value.compare(0, 5, "$HOME") == 0 && (value.size() == 5 || value[5] == '/'))
        value = home + value.substr(5);
      if (closed && !value.empty() && value[0] == '/')
        found = value;
      start = end + 1;
    }
  }
  return found.empty() ? home + "/Documents" : found;
}
} // namespace zpf
