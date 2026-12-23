// Files on the Linux clipboard and in drags (port/abi/linux/zpfm_linux_dnd.h).
#include "os_edge.hpp"
#include "../../abi/linux/zpfm_linux_dnd.h"
#include "../models/text.hpp"
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <vector>

struct ZpfFileList {
  std::vector<std::string> paths;
  bool cut = false;
};

namespace {
int hexValue(char c) {
  return c >= '0' && c <= '9'   ? c - '0'
         : c >= 'a' && c <= 'f' ? c - 'a' + 10
         : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                : -1;
}
// A file URL holds the name's bytes, each escaped but the unreserved ones;
// path is text (os_edge.hpp).
std::string encode(const std::string &path) {
  static const char hex[] = "0123456789ABCDEF";
  std::string out = "file://";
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
// A file URL's path, decoded: 0, or the refusal. A '%' that does not start
// an escape is taken as it is, as Qt's tolerant parsing takes it.
int64_t decode(const std::string &url, std::string &path) {
  // Before anything reads it as a C string: the host's comparison stops at one.
  if (url.find('\0') != std::string::npos)
    return ZPF_FILE_LIST_INVALID;
  if (url.size() < 5 || strncasecmp(url.c_str(), "file:", 5))
    return ZPF_FILE_LIST_REMOTE;
  std::string rest = url.substr(5);
  if (rest.find_first_of("?#") != std::string::npos)
    return ZPF_FILE_LIST_REMOTE;
  if (!rest.compare(0, 2, "//")) {
    const size_t slash = rest.find('/', 2);
    const std::string host = rest.substr(2, slash == std::string::npos ? std::string::npos : slash - 2);
    if (!host.empty() && strcasecmp(host.c_str(), "localhost"))
      return ZPF_FILE_LIST_REMOTE;
    rest = slash == std::string::npos ? std::string() : rest.substr(slash);
  }
  path.clear();
  for (size_t i = 0; i < rest.size(); ++i) {
    int high = -1, low = -1;
    if (rest[i] == '%' && i + 2 < rest.size() && (high = hexValue(rest[i + 1])) >= 0 &&
        (low = hexValue(rest[i + 2])) >= 0) {
      path += char(high * 16 + low);
      i += 2;
    } else
      path += rest[i];
  }
  if (path.find('\0') != std::string::npos || path.empty())
    return ZPF_FILE_LIST_INVALID;
  while (path.size() > 1 && path.back() == '/')
    path.pop_back();
  path = zpf::os::text(path); // the URL held the name's bytes
  return 0;
}
// The lines of a text: CR LF or LF, ends trimmed of spaces.
std::vector<std::string> lines(const char *data, int64_t size) {
  std::vector<std::string> out;
  std::string text(data, size_t(size)), line;
  size_t at = 0;
  while (at <= text.size()) {
    size_t end = text.find('\n', at);
    if (end == std::string::npos)
      end = text.size();
    line = text.substr(at, end - at);
    const size_t first = line.find_first_not_of(" \t\r");
    const size_t last = line.find_last_not_of(" \t\r");
    out.push_back(first == std::string::npos ? std::string() : line.substr(first, last - first + 1));
    at = end + 1;
  }
  return out;
}
int64_t urls(const std::vector<std::string> &from, size_t start, bool comments,
             std::vector<std::string> &paths) {
  for (size_t i = start; i < from.size(); ++i) {
    if (from[i].empty() || (comments && from[i][0] == '#'))
      continue;
    std::string path;
    if (const auto refusal = decode(from[i], path))
      return refusal;
    paths.push_back(path);
  }
  return 0;
}
} // namespace

extern "C" int64_t zpf_dnd_abi_version(void) {
  return ZPF_DND_ABI_VERSION;
}

extern "C" const char *zpf_file_list_format(int64_t format) {
  return format == ZPF_FILE_LIST_URIS      ? "text/uri-list"
         : format == ZPF_FILE_LIST_KDE_CUT ? "application/x-kde-cutselection"
         : format == ZPF_FILE_LIST_GNOME   ? "x-special/gnome-copied-files"
                                           : nullptr;
}

extern "C" int64_t zpf_file_list_encode(int64_t format, const char *const *paths, int64_t count, int64_t cut,
                                        char *out, int64_t capacity) {
  if (!zpf_file_list_format(format) || count < 0 || (count && !paths) || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  for (int64_t i = 0; i < count; ++i)
    if (!paths[i] || paths[i][0] != '/')
      return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::string text;
    if (format == ZPF_FILE_LIST_KDE_CUT)
      text = cut ? "1" : "0";
    else if (format == ZPF_FILE_LIST_GNOME) {
      text = cut ? "cut" : "copy";
      for (int64_t i = 0; i < count; ++i)
        text += "\n" + encode(paths[i]);
    } else
      for (int64_t i = 0; i < count; ++i)
        text += encode(paths[i]) + "\r\n";
    // The sizing call (no buffer) copies nothing, an empty list's included.
    if (out && capacity >= int64_t(text.size()))
      std::memcpy(out, text.data(), text.size());
    return int64_t(text.size());
  });
}

extern "C" int64_t zpf_file_list_decode(const char *uris, int64_t uris_size, const char *gnome,
                                        int64_t gnome_size, const char *kde_cut, int64_t kde_cut_size,
                                        ZpfFileList **out) {
  if (!out || (uris && uris_size < 0) || (gnome && gnome_size < 0) || (kde_cut && kde_cut_size < 0))
    return ZPFM_ERR_INVALID_ARG;
  *out = nullptr;
  return zpf::entry([&]() -> int64_t {
    auto list = std::make_unique<ZpfFileList>();
    std::vector<std::string> offered;
    if (uris)
      if (const auto refusal = urls(lines(uris, uris_size), 0, true, offered))
        return refusal;
    if (gnome) {
      const auto text = lines(gnome, gnome_size);
      if (text.empty() || (text[0] != "cut" && text[0] != "copy"))
        return ZPF_FILE_LIST_OPERATION;
      list->cut = text[0] == "cut";
      std::vector<std::string> listed;
      if (const auto refusal = urls(text, 1, false, listed))
        return refusal;
      if (!offered.empty() && offered != listed)
        return ZPF_FILE_LIST_CONFLICT;
      offered = listed;
    }
    if (kde_cut) {
      const std::string flag(kde_cut, size_t(kde_cut_size));
      if (flag != "0" && flag != "1")
        return ZPF_FILE_LIST_MARKER;
      if (gnome && list->cut != (flag == "1"))
        return ZPF_FILE_LIST_CUTS;
      list->cut = flag == "1";
    }
    if (offered.empty())
      return ZPF_FILE_LIST_NONE;
    list->paths = std::move(offered);
    *out = list.release();
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_file_list_count(const ZpfFileList *list) {
  return list ? int64_t(list->paths.size()) : 0;
}

extern "C" const char *zpf_file_list_path(const ZpfFileList *list, int64_t index) {
  return list && index >= 0 && index < int64_t(list->paths.size()) ? list->paths[size_t(index)].c_str()
                                                                   : nullptr;
}

extern "C" int64_t zpf_file_list_cut(const ZpfFileList *list) {
  return list && list->cut ? 1 : 0;
}

extern "C" void zpf_file_list_free(ZpfFileList *list) {
  delete list;
}

extern "C" int64_t zpf_file_list_refusal_text(int64_t refusal, ZpfTextLookup lookup, void *user, char *out,
                                              int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  const char *source = refusal == ZPF_FILE_LIST_NONE        ? ZPF_TEXT("Only local file URLs are supported")
                       : refusal == ZPF_FILE_LIST_OPERATION ? ZPF_TEXT("Invalid file clipboard operation")
                       : refusal == ZPF_FILE_LIST_CONFLICT  ? ZPF_TEXT("Conflicting file clipboard formats")
                       : refusal == ZPF_FILE_LIST_MARKER    ? ZPF_TEXT("Invalid cut marker")
                       : refusal == ZPF_FILE_LIST_CUTS      ? ZPF_TEXT("Conflicting cut markers")
                       : refusal == ZPF_FILE_LIST_REMOTE
                           ? ZPF_TEXT("Only local file URLs are supported; remote URLs are unavailable")
                       : refusal == ZPF_FILE_LIST_INVALID ? ZPF_TEXT("Invalid local file URL")
                                                          : nullptr;
  if (!source)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry(
      [&]() -> int64_t { return zpf::copyText(zpf::Text{lookup, user}(source), out, capacity); });
}

extern "C" int64_t zpf_ark_request_begin(ZpfArkRequest *request) {
  if (!request || request->struct_size != int64_t(sizeof(ZpfArkRequest)))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    static const char hex[] = "0123456789abcdef";
    std::random_device random;
    std::string path = "/org/7zpfm/drag/d";
    for (int i = 0; i < 32; ++i)
      path += hex[random() & 15];
    *request = ZpfArkRequest{sizeof(ZpfArkRequest), 0, {}};
    std::memcpy(request->path, path.c_str(), path.size() + 1);
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_ark_request_take(ZpfArkRequest *request, int64_t busy, const char *destination,
                                        char *folder, int64_t capacity) {
  if (!request || request->struct_size != int64_t(sizeof(ZpfArkRequest)) || !destination || !folder ||
      capacity < 1)
    return ZPFM_ERR_INVALID_ARG;
  *folder = 0;
  if (busy)
    return ZPF_ARK_BUSY;
  if (request->used)
    return ZPF_ARK_USED;
  return zpf::entry([&]() -> int64_t {
    std::string local;
    if (destination[0] == '/')
      local = destination;
    else if (decode(destination, local))
      return ZPF_ARK_FOLDER;
    struct stat st{};
    std::string resolved;
    errno = 0;
    if (local.empty() || local[0] != '/' || zpf::os::stat(local.c_str(), &st) || !S_ISDIR(st.st_mode) ||
        zpf::os::realpath(local.c_str(), resolved))
      return errno == ENOMEM ? ZPFM_ERR_NO_MEM : ZPF_ARK_FOLDER;
    const size_t length = resolved.size();
    if (int64_t(length) >= capacity)
      return ZPFM_ERR_NAME_TOO_LONG;
    std::memcpy(folder, resolved.c_str(), length + 1);
    request->used = 1;
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_ark_refusal_text(int64_t refusal, ZpfTextLookup lookup, void *user, char *out,
                                        int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  const char *source = refusal == ZPF_ARK_BUSY   ? ZPF_TEXT("An extraction is already in progress")
                       : refusal == ZPF_ARK_USED ? ZPF_TEXT("Drag already consumed")
                       : refusal == ZPF_ARK_FOLDER
                           ? ZPF_TEXT("Only an existing local destination directory is supported")
                           : nullptr;
  if (!source)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry(
      [&]() -> int64_t { return zpf::copyText(zpf::Text{lookup, user}(source), out, capacity); });
}
