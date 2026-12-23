// Naming policy shared by both frontends (port/abi/naming/zpfm_naming.h).
#include "../../abi/naming/zpfm_naming.h"

#include "../../../vendor/7zip/CPP/Common/Common.h"

#include "../../../vendor/7zip/CPP/Common/MyString.h"
#include "../../../vendor/7zip/CPP/Common/UTFConvert.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/ArchiveName.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/ExtractingFilePath.h"

#include <algorithm>
#include <cstring>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>
#include "../ops/exception_barrier.hpp"
#include "name_rules.hpp"
#include "../ops/archive_names.hpp"
#include "../os/ustring_text.hpp"

namespace {

constexpr int64_t kRules = ZPF_NAME_PATH | ZPF_NAME_ABSOLUTE | ZPF_NAME_NO_BACKSLASH | ZPF_NAME_ARCHIVE;

int64_t copyOut(const std::string &text, char *out, int64_t capacity) {
  const int64_t length = static_cast<int64_t>(text.size());
  if (out && capacity > length)
    std::memcpy(out, text.c_str(), static_cast<size_t>(length) + 1);
  return length;
}

// Untrusted names must be valid UTF-8; upstream conversion would escape bytes.
bool toUnicode(const char *text, UString &out) {
  if (!zpf::valid_utf8(reinterpret_cast<const unsigned char *>(text), std::strlen(text)))
    return false;
  out = zpf::wide(text);
  return true;
}

} // namespace

extern "C" int64_t zpf_naming_abi_version(void) {
  return ZPF_NAMING_ABI_VERSION;
}

extern "C" int64_t zpf_name_check(const char *text, int64_t length, int64_t rules) {
  if (!text || length < 0 || (rules & ~kRules) || ((rules & ZPF_NAME_PATH) && (rules & ZPF_NAME_ABSOLUTE)))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    try {
      return zpf::name_reasons(text, static_cast<size_t>(length), rules);
    } catch (const std::length_error &) {
      return ZPFM_ERR_INVALID_ARG; // a length no string can hold
    }
  });
}

extern "C" int64_t zpf_archive_default_name(const char *const *paths, int64_t count, int64_t hash, char *out,
                                            int64_t capacity) {
  if (count < 0 || (count && !paths) || (hash != 0 && hash != 1) || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    UStringVector items;
    for (int64_t i = 0; i < count; ++i) {
      UString path;
      if (!paths[i] || !toUnicode(paths[i], path))
        return ZPFM_ERR_INVALID_ARG;
      items.Add(path);
    }
    // A link to a folder is named as a folder, as 7zFM takes a directory link
    // (its attributes say directory); upstream's POSIX Find does not follow it.
    NWindows::NFile::NFind::CFileInfo linked;
    const NWindows::NFile::NFind::CFileInfo *info = nullptr;
    if (items.Size() == 1 && linked.Find_FollowLink(us2fs(items[0])) && linked.IsDir())
      info = &linked;
    UString baseName;
    const UString name = CreateArchiveName(items, hash != 0, info, baseName);
    return copyOut(zpf::utf8(name), out, capacity);
  });
}

extern "C" int64_t zpf_extract_folder_name(const char *archive_name, char *out, int64_t capacity) {
  if (!archive_name || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    UString name;
    if (!toUnicode(archive_name, name))
      return ZPFM_ERR_INVALID_ARG;
    // Upstream's GetSubFolderNameForExtract (ContextMenu.cpp).
    const int dot = name.ReverseFind_Dot();
    UString result;
    if (dot < 0) {
      result = Get_Correct_FsFile_Name(name);
      result.Add_Char('~');
    } else {
      const UString extension = name.Ptr(static_cast<unsigned>(dot) + 1);
      result = name.Left(static_cast<unsigned>(dot));
      result.TrimRight();
      const int second = result.ReverseFind_Dot();
      if (second > 0) {
        const UString inner = result.Ptr(static_cast<unsigned>(second) + 1);
        static const char *const volumeFormats[] = {"7z", "bz2", "gz", "rar", "zip"};
        bool volume = false;
        if (extension.IsEqualTo_Ascii_NoCase("001")) {
          for (const char *format : volumeFormats)
            volume = volume || inner.IsEqualTo_Ascii_NoCase(format);
        } else if (extension.IsEqualTo_Ascii_NoCase("rar")) {
          volume = inner.IsEqualTo_Ascii_NoCase("part001") || inner.IsEqualTo_Ascii_NoCase("part01") ||
                   inner.IsEqualTo_Ascii_NoCase("part1");
        }
        if (volume)
          result.DeleteFrom(static_cast<unsigned>(second));
        result.TrimRight();
      }
      result = Get_Correct_FsFile_Name(result);
    }
    return copyOut(zpf::utf8(result), out, capacity);
  });
}

// Names compare one component at a time ('/' before any other byte), so a
// name's descendants follow it at once and the last name kept decides.
extern "C" int64_t zpf_names_topmost(const char *const *names, int64_t count, int64_t *kept) {
  if (count < 0 || (count && (!names || !kept)))
    return ZPFM_ERR_INVALID_ARG;
  for (int64_t i = 0; i < count; i++)
    if (!names[i])
      return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::vector<int64_t> order((size_t)count);
    for (int64_t i = 0; i < count; i++)
      order[(size_t)i] = i;
    const auto byComponent = [names](int64_t a, int64_t b) {
      const auto *x = reinterpret_cast<const unsigned char *>(names[a]);
      const auto *y = reinterpret_cast<const unsigned char *>(names[b]);
      for (;; ++x, ++y) {
        const unsigned cx = *x == '/' ? 1u : *x ? *x + 1u : 0u;
        const unsigned cy = *y == '/' ? 1u : *y ? *y + 1u : 0u;
        if (cx != cy)
          return cx < cy;
        if (!cx)
          return false;
      }
    };
    std::stable_sort(order.begin(), order.end(), byComponent);
    int64_t result = 0;
    const char *last = nullptr;
    size_t lastLength = 0;
    for (const auto i : order) {
      const char *name = names[i];
      const bool covered = last && std::strncmp(name, last, lastLength) == 0 &&
                           (name[lastLength] == '\0' || name[lastLength] == '/');
      kept[i] = covered ? 0 : 1;
      if (covered)
        continue;
      last = name;
      lastLength = std::strlen(name);
      result++;
    }
    return result;
  });
}

extern "C" int64_t zpf_archive_name(const char *text, int64_t direction, char *out, int64_t capacity) {
  if (!text || capacity < 0 || (!out && capacity) ||
      (direction != ZPF_ARCHIVE_NAME_SHOWN && direction != ZPF_ARCHIVE_NAME_ITEM &&
       direction != ZPF_ARCHIVE_NAME_WRITTEN))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::string result;
    const std::string given(text);
    if (direction == ZPF_ARCHIVE_NAME_ITEM)
      result = given.empty() ? std::string() : zpf::archivePathIdentity(given);
    else if (direction == ZPF_ARCHIVE_NAME_WRITTEN)
      result = given.empty() || !zpf::archiveWrittenPath(given, true, result) ? given : result;
    else
      result = given.empty() ? given : zpf::archiveShown(given);

    const auto length = static_cast<int64_t>(result.size());
    if (capacity > length) {
      std::memcpy(out, result.data(), result.size());
      out[length] = '\0';
    }
    return length;
  });
}
