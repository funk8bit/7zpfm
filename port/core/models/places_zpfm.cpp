// Portable application-shared favourites/history. KV owns persistence, never Qt.
#define ZPFM_API __attribute__((visibility("default")))
#include "text.hpp"
#include "../ops/zpf_folder.h"
#include "zpfm_kv.hpp"
#include "../../abi/places/zpfm_places.h"
#include "../../../vendor/7zip/CPP/Common/UTFConvert.h"
#include "../os/ustring_text.hpp"
#include <mutex>
#include <string>
#include <vector>
#include <new>
#include <cstring>

namespace {
std::mutex placesMutex;
using List = std::vector<std::string>;
const char *key(int64_t kind) {
  return kind == ZPFM_PLACES_BOOKMARKS ? "FM/BookmarksV1" : "FM/HistoryV1";
}
// The longest place kept, in bytes of UTF-8.
constexpr size_t kLongest = 4096;
bool unicode(const std::string &s, UString &u, size_t longest = kLongest) {
  if (s.size() > longest)
    return false;
  for (size_t i = 0; i < s.size();) {
    unsigned char c = s[i++];
    if (!c)
      return false;
    if (c < 0x80)
      continue;
    unsigned n, cp, min;
    if (c >= 0xc2 && c <= 0xdf) {
      n = 1;
      cp = c & 31;
      min = 0x80;
    } else if (c >= 0xe0 && c <= 0xef) {
      n = 2;
      cp = c & 15;
      min = 0x800;
    } else if (c >= 0xf0 && c <= 0xf4) {
      n = 3;
      cp = c & 7;
      min = 0x10000;
    } else
      return false;
    if (i + n > s.size())
      return false;
    while (n--) {
      c = s[i++];
      if ((c & 0xc0) != 0x80)
        return false;
      cp = (cp << 6) | (c & 63);
    }
    if (cp < min || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
      return false;
  }
  u = zpf::wide(s);
  return true;
}
bool same(const std::string &a, const std::string &b) {
  if (a.compare(0, 11, "zpfm:place:") == 0 || b.compare(0, 11, "zpfm:place:") == 0)
    return a == b;
  UString ua, ub;
  unicode(a, ua);
  unicode(b, ub);
  return ua.IsEqualTo_NoCase(ub);
}
void unique(List &list) {
  for (size_t i = 0; i < list.size(); ++i)
    for (size_t j = i + 1; j < list.size();)
      if (same(list[i], list[j]))
        list.erase(list.begin() + j);
      else
        ++j;
}
int hex(char c) {
  return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}
int64_t read(int64_t kind, List &list) {
  AString raw;
  int r = NZpfm::NKv::Read_String(key(kind), raw);
  if (r < 0)
    return NZpfm::NKv::Result(r);
  if (r == 1) {
    if (kind == ZPFM_PLACES_BOOKMARKS)
      list.resize(ZPFM_BOOKMARK_COUNT);
    return ZPFM_OK;
  }
  std::string s = raw.Ptr();
  if (s.compare(0, 2, "1:") != 0)
    return ZPFM_ERR_DATA;
  size_t start = 2;
  while (start < s.size()) {
    const size_t end = s.find(':', start);
    if (end == std::string::npos || (end - start) % 2)
      return ZPFM_ERR_DATA;
    std::string path;
    for (size_t i = start; i < end; i += 2) {
      int a = hex(s[i]), b = hex(s[i + 1]);
      if (a < 0 || b < 0)
        return ZPFM_ERR_DATA;
      path += char(a * 16 + b);
    }
    UString u;
    if (!unicode(path, u))
      return ZPFM_ERR_DATA;
    list.push_back(path);
    if (list.size() > ZPFM_HISTORY_LIMIT)
      return ZPFM_ERR_DATA;
    start = end + 1;
  }
  if (kind == ZPFM_PLACES_BOOKMARKS && list.size() != ZPFM_BOOKMARK_COUNT)
    return ZPFM_ERR_DATA;
  return ZPFM_OK;
}
int64_t write(ZpfmCtx *ctx, int64_t kind, const List &list) {
  std::string s = "1:";
  const char digits[] = "0123456789abcdef";
  for (const auto &path : list) {
    for (unsigned char c : path) {
      s += digits[c >> 4];
      s += digits[c & 15];
    }
    s += ':';
  }
  if (const int failure = NZpfm::NKv::Write_String(key(kind), AString(s.c_str()))) {
    ctx->MessageSource = ZPF_TEXT("Could not save favourites/history settings");
    ctx->MessageHasArgument = false;
    ctx->MessageArgument.Empty();
    ctx->Message = ctx->MessageSource;
    return NZpfm::NKv::Result(failure);
  }
  ctx->Message.Empty();
  return ZPFM_OK;
}
// Folders History as the process keeps it, as upstream's CFolderHistory in
// its app state: read from the store once, then changed by each visit and by
// the Folders History window's OK, and saved at Exit (zpf_places_history_save)
// as CApp::Save saves it. saved is the list as the store holds it, so that a
// list unchanged since it was read, or last saved, writes nothing. Under
// placesMutex.
struct KeptHistory {
  bool read = false;
  List list, saved;
};
KeptHistory kept;
// The history kept, read from the store the first time: a store that cannot
// be read is read again at the next call, as every other value is.
int64_t keptHistory(List *&out) {
  if (!kept.read) {
    List list;
    if (const int64_t r = read(ZPFM_PLACES_HISTORY, list))
      return r;
    kept.saved = list;
    kept.list.swap(list);
    kept.read = true;
  }
  out = &kept.list;
  return ZPFM_OK;
}
// A visit: path first, newest first, its case twins and the oldest past the
// limit left out. Nothing is written; no message of an earlier call is left.
int64_t visit(ZpfmCtx *ctx, const std::string &path) {
  List *list;
  if (const int64_t r = keptHistory(list))
    return r;
  List next = *list;
  next.insert(next.begin(), path);
  unique(next);
  if (next.size() > ZPFM_HISTORY_LIMIT)
    next.resize(ZPFM_HISTORY_LIMIT);
  list->swap(next);
  ctx->Message.Empty();
  return ZPFM_OK;
}
// Folders History keeps the folders whose path fits, as the dialogs' lists do
// (DIVERGENCES.md): a deeper one is kept nowhere and its visit is no failure,
// but a path that is not UTF-8 is refused whatever its length.
// A bookmark of a place 7zpfm does not keep: a path longer than its settings
// keep, said in upstream's words for an operation refused in a folder with a
// long path, or one that is not UTF-8. No message of an earlier call is left
// to follow the refusal.
int64_t refused(ZpfmCtx *ctx, const std::string &path) {
  ctx->Message.Empty();
  return path.size() > kLongest ? ZPFM_ERR_LONG_PATH : ZPFM_ERR_INVALID_ARG;
}
int64_t unkept(ZpfmCtx *ctx, const std::string &path) {
  UString u;
  if (!unicode(path, u, path.size()))
    return ZPFM_ERR_INVALID_ARG;
  ctx->Message.Empty();
  return ZPFM_OK;
}
} // namespace
extern "C" {
int64_t zpf_places_abi_version(void) {
  return ZPF_PLACES_ABI_VERSION;
}
int64_t zpf_places_save(ZpfmCtx *ctx, int64_t kind, int64_t index, const char *identity) {
  ZpfCtxUse use(ctx);
  if (!ctx || !identity || kind < 0 || kind > 1 ||
      (kind == 0 ? (index < 0 || index >= ZPFM_BOOKMARK_COUNT) : index != -1))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    UString u;
    std::string path = identity;
    if (kind == ZPFM_PLACES_HISTORY && path.size() > kLongest)
      return unkept(ctx, path);
    if (!unicode(path, u))
      return refused(ctx, path);
    std::lock_guard<std::mutex> lock(placesMutex);
    if (kind == ZPFM_PLACES_HISTORY)
      return visit(ctx, path);
    List list;
    auto r = read(kind, list);
    if (r)
      return r;
    list[index] = path;
    return write(ctx, kind, list);
  });
}
int64_t zpfm_places_get(ZpfmCtx *ctx, int64_t kind, int64_t index, ZpfmProp *out, char *text,
                        int64_t capacity) {
  ZpfCtxUse use(ctx);
  if (!ctx || !out || kind < 0 || kind > 1 || index < -1 || !zpf_text_args_valid(text, capacity))
    return ZPFM_ERR_INVALID_ARG;
  *out = {};
  return zpf::entry([&]() -> int64_t {
    std::lock_guard<std::mutex> lock(placesMutex);
    // The bookmarks as the store holds them; the history as kept.
    List stored, *shown = &stored;
    auto r = kind == ZPFM_PLACES_HISTORY ? keptHistory(shown) : read(kind, stored);
    if (r)
      return r;
    const List &list = *shown;
    if (index == -1) {
      out->kind = ZPFM_KIND_I64;
      out->v.i64 = list.size();
      return ZPFM_OK;
    }
    if ((uint64_t)index >= list.size())
      return ZPFM_ERR_NOT_FOUND;
    return zpf_text_result(out, list[index].data(), list[index].size(), text, capacity);
  });
}
int64_t zpfm_bookmark_set(ZpfmCtx *ctx, int64_t slot, ZpfmFolder *folder) {
  ZpfCtxUse use(ctx);
  if (!ctx || !folder || folder->Ctx != ctx || slot < 0 || slot >= ZPFM_BOOKMARK_COUNT)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    UString u;
    std::string path = folder->Path.Ptr();
    if (!unicode(path, u))
      return refused(ctx, path);
    std::lock_guard<std::mutex> lock(placesMutex);
    List list;
    auto r = read(0, list);
    if (r)
      return r;
    list[slot] = path;
    return write(ctx, 0, list);
  });
}
int64_t zpfm_history_visit(ZpfmFolder *folder) {
  ZpfCtxUse use(folder);
  if (!folder || !folder->Ctx)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    UString u;
    std::string path = folder->Path.Ptr();
    if (path.size() > kLongest)
      return unkept(folder->Ctx, path);
    if (!unicode(path, u))
      return ZPFM_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lock(placesMutex);
    return visit(folder->Ctx, path);
  });
}
int64_t zpfm_history_replace(ZpfmCtx *ctx, const ZpfmProp *paths, int64_t count) {
  ZpfCtxUse use(ctx);
  if (!ctx || count < 0 || count > ZPFM_HISTORY_LIMIT || (!paths && count))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    List list;
    for (int64_t i = 0; i < count; ++i) {
      if (paths[i].kind != ZPFM_KIND_STR || paths[i].flags || !paths[i].v.str)
        return ZPFM_ERR_INVALID_ARG;
      std::string path = paths[i].v.str;
      UString u;
      if (!unicode(path, u))
        return ZPFM_ERR_INVALID_ARG;
      list.push_back(path);
    }
    unique(list);
    // The window's OK changes the history kept, as upstream's FoldersHistory
    // changes CFolderHistory; Exit saves it.
    std::lock_guard<std::mutex> lock(placesMutex);
    List *current;
    if (const int64_t r = keptHistory(current))
      return r;
    current->swap(list);
    ctx->Message.Empty();
    return ZPFM_OK;
  });
}
int64_t zpf_places_history_save(ZpfmCtx *ctx) {
  ZpfCtxUse use(ctx);
  if (!ctx)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::lock_guard<std::mutex> lock(placesMutex);
    // Nothing read, or nothing changed since it was read or saved: the store
    // is left as it is.
    if (!kept.read || kept.list == kept.saved) {
      ctx->Message.Empty();
      return ZPFM_OK;
    }
    if (const int64_t r = write(ctx, ZPFM_PLACES_HISTORY, kept.list))
      return r;
    kept.saved = kept.list;
    return ZPFM_OK;
  });
}
}

extern "C" int64_t zpf_places_caption(const char *stored, int64_t *kind, ZpfTextLookup lookup, void *user,
                                      char *out, int64_t capacity) {
  if (!stored || !kind || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const std::string text = stored;
    *kind = text == ZPFM_PATH_VOLUMES                 ? ZPF_PLACE_VOLUMES
            : text.compare(0, 11, "zpfm:place:") == 0 ? ZPF_PLACE_UNAVAILABLE
                                                      : ZPF_PLACE_PATH;
    const zpf::Text t{lookup, user};
    if (*kind != ZPF_PLACE_PATH)
      return zpf::copyText(
          t(*kind == ZPF_PLACE_VOLUMES ? ZPF_TEXT("Volumes") : ZPF_TEXT("Unavailable saved location")), out,
          capacity);
    std::string caption;
    for (const char c : zpf::reduced(text, 100, 50))
      caption += c == '\t' ? "\\t" : c == '\r' ? "\\r" : c == '\n' ? "\\n" : std::string(1, c);
    return zpf::copyText(caption.empty() ? "-" : caption, out, capacity);
  });
}
extern "C" int64_t zpf_places_menu_row(int64_t row, int64_t index, const char *stored, const char **key,
                                       ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  static const char *const keys[2][ZPFM_BOOKMARK_COUNT] = {
      {"Alt+Shift+0", "Alt+Shift+1", "Alt+Shift+2", "Alt+Shift+3", "Alt+Shift+4", "Alt+Shift+5",
       "Alt+Shift+6", "Alt+Shift+7", "Alt+Shift+8", "Alt+Shift+9"},
      {"Alt+0", "Alt+1", "Alt+2", "Alt+3", "Alt+4", "Alt+5", "Alt+6", "Alt+7", "Alt+8", "Alt+9"}};
  if (key)
    *key = nullptr;
  if (!key || (row != ZPF_PLACES_MENU_SET && row != ZPF_PLACES_MENU_OPEN) || index < 0 ||
      (row == ZPF_PLACES_MENU_OPEN && !stored) || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  if (index >= ZPFM_BOOKMARK_COUNT)
    return ZPFM_ERR_NOT_FOUND;
  *key = keys[row][index];
  if (row == ZPF_PLACES_MENU_OPEN) {
    int64_t kind = ZPF_PLACE_PATH;
    return zpf_places_caption(stored, &kind, lookup, user, out, capacity);
  }
  return zpf::entry([&]() -> int64_t {
    return zpf::copyText(zpf::Text{lookup, user}(ZPF_TEXT("Bookmark")) + " " + char('0' + index), out,
                         capacity);
  });
}
