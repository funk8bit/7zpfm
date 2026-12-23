// The path histories of upstream's Copy, Add and Extract dialogs
// (zpfm_places.h): upstream's string lists of earlier destinations
// (ViewSettings.cpp SaveCopyHistory, ZipRegistry.cpp ArcHistory and
// PathHistory), newest first, read and saved through the store's functions.
// Built alone too, with the dialogs' models (the Qt dialogs' own tests): no
// engine and no upstream code.
#include "../../abi/places/zpfm_places.h"
#include "../../abi/transfer/zpfm_transfer_target.h"
#include "name_rules.hpp"
#include "text.hpp"
#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <memory>
#include <string>
#include <vector>

struct ZpfHistory {
  int64_t which = 0;
  std::vector<std::string> entries; // every one read, as upstream's list holds them
};

namespace {
struct HistoryKind {
  const char *key;
  size_t listed; // the entries the dialog lists
  size_t kept;   // the entries its OK saves
};
// Copy lists every entry and keeps 20 (App.cpp OnCopy); Add 20
// (CompressDialog.cpp kHistorySize); Extract 16 (ExtractDialog.cpp).
const HistoryKind *historyKind(int64_t which) {
  static const HistoryKind kinds[] = {{"FM/CopyHistory", SIZE_MAX, 20},
                                      {"Compression/ArcHistory", 20, 20},
                                      {"Extraction/PathHistory", 16, 16}};
  return which >= ZPF_HISTORY_COPY && which <= ZPF_HISTORY_EXTRACT ? &kinds[which - 1] : nullptr;
}
size_t listedCount(const ZpfHistory &history) {
  return std::min(history.entries.size(), historyKind(history.which)->listed);
}

// UTF-8 already checked, as code points.
std::u32string codePoints(const std::string &s) {
  std::u32string out;
  for (size_t i = 0; i < s.size();) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    const size_t n = c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
    char32_t cp = n == 1 ? c : n == 2 ? c & 0x1f : n == 3 ? c & 0x0f : c & 0x07;
    for (size_t j = 1; j < n && i + j < s.size(); ++j)
      cp = (cp << 6) | (static_cast<unsigned char>(s[i + j]) & 0x3f);
    out += cp;
    i += n;
  }
  return out;
}
// Upstream's MyCharUpper: ASCII by itself, the rest by towupper.
char32_t upper(char32_t c) {
  if (c < 'a')
    return c;
  if (c <= 'z')
    return c - 0x20;
  if (c <= 0x7f)
    return c;
  return static_cast<char32_t>(std::towupper(static_cast<wint_t>(c)));
}
// As upstream's IsEqualTo_NoCase.
bool sameEntry(const std::string &a, const std::string &b) {
  const std::u32string ua = codePoints(a), ub = codePoints(b);
  if (ua.size() != ub.size())
    return false;
  for (size_t i = 0; i < ua.size(); ++i)
    if (ua[i] != ub[i] && upper(ua[i]) != upper(ub[i]))
      return false;
  return true;
}

// Upstream's string list (Registry.cpp SetValue_Strings): each entry in
// UTF-16LE with its NUL, nothing after.
void unit(std::vector<unsigned char> &s, unsigned u) {
  s.push_back(static_cast<unsigned char>(u));
  s.push_back(static_cast<unsigned char>(u >> 8));
}
std::vector<unsigned char> encoded(const std::vector<std::string> &list) {
  std::vector<unsigned char> s;
  for (const auto &item : list) {
    for (char32_t c : codePoints(item))
      if (c > 0xffff) {
        unit(s, 0xd800 + ((c - 0x10000) >> 10));
        unit(s, 0xdc00 + ((c - 0x10000) & 1023));
      } else
        unit(s, c);
    unit(s, 0);
  }
  return s;
}
void append(std::string &s, char32_t c) {
  if (c < 0x80)
    s += static_cast<char>(c);
  else if (c < 0x800) {
    s += static_cast<char>(0xc0 | (c >> 6));
    s += static_cast<char>(0x80 | (c & 0x3f));
  } else if (c < 0x10000) {
    s += static_cast<char>(0xe0 | (c >> 12));
    s += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
    s += static_cast<char>(0x80 | (c & 0x3f));
  } else {
    s += static_cast<char>(0xf0 | (c >> 18));
    s += static_cast<char>(0x80 | ((c >> 12) & 0x3f));
    s += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
    s += static_cast<char>(0x80 | (c & 0x3f));
  }
}
// GetValue_Strings: an odd size, or a lone surrogate, reads as nothing; the
// text after the last NUL is no entry; blank entries are kept.
std::vector<std::string> decoded(const unsigned char *bytes, size_t size) {
  std::vector<std::string> list;
  if (size % 2)
    return list;
  std::string item;
  for (size_t i = 0; i < size; i += 2) {
    char32_t c = bytes[i] | (bytes[i + 1] << 8);
    if (!c) {
      list.push_back(item);
      item.clear();
      continue;
    }
    if (c >= 0xd800 && c <= 0xdbff) {
      const char32_t d = i + 3 < size ? char32_t(bytes[i + 2] | (bytes[i + 3] << 8)) : 0;
      if (d < 0xdc00 || d > 0xdfff)
        return {};
      c = 0x10000 + ((c - 0xd800) << 10) + (d - 0xdc00);
      i += 2;
    } else if (c >= 0xdc00 && c <= 0xdfff)
      return {};
    append(item, c);
  }
  return list;
}

// NormalizeDirPathPrefix: a separator after a folder, none after nothing.
std::string folderEntry(std::string s) {
  if (!s.empty() && s.back() != '/')
    s += '/';
  return s;
}
// A list is kept to what fits in 16 KiB of UTF-16, its oldest entries left
// out, so the three histories cannot fill the 1 MiB settings file (each unit
// takes 8 bytes there).
constexpr size_t kHistoryBytes = 16384;
size_t encodedSize(const std::string &item) {
  size_t units = 1;
  for (char32_t c : codePoints(item))
    units += c > 0xffff ? 2 : 1;
  return units * 2;
}
// The typed text names a folder: a trailing '/', "." or ".." (as
// zpf_transfer_target reads it).
bool folderForm(const std::string &text) {
  const auto slash = text.find_last_of('/');
  const std::string last = slash == std::string::npos ? text : text.substr(slash + 1);
  return last.empty() || last == "." || last == "..";
}
bool entryOk(const std::string &entry) {
  return entry.size() <= 4096 && entry.find('\0') == std::string::npos &&
         zpf::valid_utf8(reinterpret_cast<const unsigned char *>(entry.data()), entry.size());
}
int64_t written(ZpfExtractSettingsSet set, int64_t which, std::vector<std::string> list) {
  size_t total = 0, kept = 0;
  while (kept < list.size() && (kept == 0 || total + encodedSize(list[kept]) <= kHistoryBytes))
    total += encodedSize(list[kept++]);
  list.resize(kept);
  const std::vector<unsigned char> bytes = encoded(list);
  ZpfmSetting value{};
  value.bytes = bytes.data();
  value.size = static_cast<int64_t>(bytes.size());
  return set(historyKind(which)->key, ZPFM_SETTING_BLOB, &value);
}
// AddUniqueString: appended unless it names the same as one there.
void addUnique(std::vector<std::string> &list, const std::string &item) {
  if (std::none_of(list.begin(), list.end(), [&](const std::string &s) { return sameEntry(s, item); }))
    list.push_back(item);
}
} // namespace

extern "C" int64_t zpf_history_load(ZpfExtractSettingsGet get, int64_t which, ZpfHistory **out) {
  const HistoryKind *kind = historyKind(which);
  if (!get || !kind || !out)
    return ZPFM_ERR_INVALID_ARG;
  *out = nullptr;
  return zpf::entry([&]() -> int64_t {
    auto history = std::make_unique<ZpfHistory>();
    history->which = which;
    std::vector<char> buffer(4096);
    for (;;) {
      ZpfmSetting value{};
      const int64_t r = get(kind->key, ZPFM_SETTING_BLOB, &value, buffer.data(), int64_t(buffer.size()));
      if (r > 0 && size_t(r) > buffer.size()) {
        buffer.resize(size_t(r));
        continue;
      }
      if (r == ZPFM_ERR_NO_MEM)
        return r;
      // Anything else that cannot be read lists nothing, as upstream's
      // GetValue_Strings then leaves its list empty.
      if (r == ZPFM_OK && value.size >= 0 && (value.bytes || !value.size))
        history->entries = decoded(value.bytes, size_t(value.size));
      break;
    }
    *out = history.release();
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_history_count(const ZpfHistory *history) {
  return history ? int64_t(listedCount(*history)) : 0;
}

extern "C" const char *zpf_history_entry(const ZpfHistory *history, int64_t index) {
  if (!history || index < 0 || uint64_t(index) >= listedCount(*history))
    return nullptr;
  return history->entries[size_t(index)].c_str();
}

extern "C" void zpf_history_free(ZpfHistory *history) {
  delete history;
}

extern "C" int64_t zpf_history_save_copy(ZpfExtractSettingsSet set, const ZpfHistory *history,
                                         const ZpfTransferTarget *target, int64_t kind, const char *path) {
  if (!set || !history || history->which != ZPF_HISTORY_COPY || !target || !target->text ||
      target->count < 1 || !path || path[0] != '/' ||
      (kind != ZPF_TARGET_FOLDER && kind != ZPF_TARGET_OTHER_PANEL && kind != ZPF_TARGET_ARCHIVE &&
       kind != ZPF_TARGET_NAME))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // As OnCopy's destPath once its folders are made: one item's path as
    // typed (a new name, or a folder typed without '/'), else a folder with
    // its '/'.
    const bool asTyped = kind == ZPF_TARGET_NAME || (target->count == 1 && !folderForm(target->text));
    const std::string entry = asTyped ? std::string(path) : folderEntry(path);
    if (!entryOk(entry))
      return ZPFM_ERR_INVALID_ARG;
    // AddUniqueStringToHeadOfList: every entry that names the same goes, the
    // new one goes first; then 20 kept.
    std::vector<std::string> list{entry};
    for (const auto &item : history->entries)
      if (!sameEntry(item, entry))
        list.push_back(item);
    if (list.size() > historyKind(ZPF_HISTORY_COPY)->kept)
      list.resize(historyKind(ZPF_HISTORY_COPY)->kept);
    return written(set, ZPF_HISTORY_COPY, list);
  });
}

extern "C" int64_t zpf_history_save_archive(ZpfExtractSettingsSet set, const ZpfHistory *history,
                                            const char *folder, const char *name) {
  if (!set || !history || history->which != ZPF_HISTORY_ARCHIVE || !folder || folder[0] != '/' || !name)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // GetFinalPath_Smart: the name trimmed and made full against the folder;
    // the extension the archive gets is not added.
    const std::string entry = zpf::absolute_path(folder, zpf::trimmed(name));
    if (!entryOk(entry))
      return ZPFM_ERR_INVALID_ARG;
    // The archive's path, then the earlier ones each added unless it names
    // the same as one there, up to 20.
    std::vector<std::string> list{entry};
    for (size_t i = 0; i < history->entries.size() && list.size() < historyKind(ZPF_HISTORY_ARCHIVE)->kept;
         ++i)
      addUnique(list, history->entries[i]);
    return written(set, ZPF_HISTORY_ARCHIVE, list);
  });
}

extern "C" int64_t zpf_history_save_extract(ZpfExtractSettingsSet set, const ZpfHistory *history,
                                            const char *directory, const char *name, int64_t picked) {
  if (!set || !history || history->which != ZPF_HISTORY_EXTRACT || !directory || picked < -1)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // As upstream's OnOK: the text trimmed with its separator, then the
    // separate folder's name, trimmed, with its own.
    std::string entry = folderEntry(zpf::trimmed(directory));
    if (name)
      entry = folderEntry(entry + zpf::trimmed(name));
    if (!entryOk(entry))
      return ZPFM_ERR_INVALID_ARG;
    // An entry counts as picked while the folder's text is that entry;
    // typed into a full list, the last entry listed makes room.
    const size_t listed = listedCount(*history);
    if (picked >= int64_t(listed) ||
        (picked >= 0 && zpf::trimmed(history->entries[size_t(picked)]) != zpf::trimmed(directory)))
      picked = -1;
    if (picked < 0 && listed >= historyKind(ZPF_HISTORY_EXTRACT)->listed)
      picked = int64_t(listed) - 1;
    // Then each entry listed but the one picked, trimmed, unless it names the
    // same as one there.
    std::vector<std::string> list{entry};
    for (size_t i = 0; i < listed; ++i)
      if (int64_t(i) != picked)
        addUnique(list, zpf::trimmed(history->entries[i]));
    return written(set, ZPF_HISTORY_EXTRACT, list);
  });
}
