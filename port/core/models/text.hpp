#pragma once
#include "../../abi/text/zpfm_text.h"
#include "../ops/exception_barrier.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <cstring>
#include <algorithm>
#include <cerrno>
#include <memory>
#include <mutex>
#include <vector>
// Literal marker extracted with the fixed runtime context, without Qt in core.
#define ZPF_TEXT(source) source
namespace zpf {
struct Text {
  ZpfTextLookup lookup = nullptr;
  void *user = nullptr;
  std::string operator()(const char *source, const char *argument = nullptr) const {
    if (lookup)
      if (const char *translated = lookup(user, source, argument))
        return translated;
    std::string result(source);
    if (argument) {
      size_t pos = 0;
      while ((pos = result.find("%1", pos)) != std::string::npos) {
        result.replace(pos, 2, argument);
        pos += std::char_traits<char>::length(argument);
      }
    }
    return result;
  }
};

// The catalogue a frontend installs (zpf_language_install), for text the core
// composes without a lookup of its own: upstream's messages for extraction,
// copies and archive updates, and units. English until one is installed. A
// catalogue never changes once read, so any thread reads it, holding it for
// the call; each result is copied at once.
struct UserCatalogue {
  std::mutex mutex;
  std::shared_ptr<const void> catalogue;
  const char *(*text)(const void *catalogue, const char *context, const char *source) = nullptr;
};
inline UserCatalogue &user_catalogue() {
  static UserCatalogue shared;
  return shared;
}
inline const char *user_lookup_call(void *, const char *source, const char *argument) {
  thread_local std::string copy;
  auto &shared = user_catalogue();
  std::shared_ptr<const void> held;
  const char *(*text)(const void *, const char *, const char *) = nullptr;
  {
    std::lock_guard<std::mutex> lock(shared.mutex);
    held = shared.catalogue;
    text = shared.text;
  }
  const char *translated = held && text ? text(held.get(), "7zpfm", source) : nullptr;
  if (!translated)
    return nullptr;
  copy = translated;
  if (argument) {
    size_t pos = 0;
    while ((pos = copy.find("%1", pos)) != std::string::npos) {
      copy.replace(pos, 2, argument);
      pos += std::char_traits<char>::length(argument);
    }
  }
  return copy.c_str();
}
inline Text user_text() {
  return {user_lookup_call, nullptr};
}
// A sentence both frontends show (zpf_frontend_text, zpfm_text.h), in t's
// words; empty for an id not listed. Out of memory is thrown.
std::string frontend_text(int64_t id, const char *first, const char *second, const Text &t);
// A system error (an errno value) in t's words, as upstream gives the system's
// message: the common ones are worded for translation, any other is the
// system's own text.
inline std::string error_text(int error, const Text &t) {
  static const struct {
    int error;
    const char *text;
  } words[] = {
      {EPERM, ZPF_TEXT("Operation not permitted")},
      {ENOENT, ZPF_TEXT("No such file or directory")},
      {EIO, ZPF_TEXT("Input/output error")},
      {EACCES, ZPF_TEXT("Permission denied")},
      {EBUSY, ZPF_TEXT("Device or resource busy")},
      {EEXIST, ZPF_TEXT("File exists")},
      {EXDEV, ZPF_TEXT("Invalid cross-device link")},
      {ENOTDIR, ZPF_TEXT("Not a directory")},
      {EISDIR, ZPF_TEXT("Is a directory")},
      {EINVAL, ZPF_TEXT("Invalid argument")},
      {EMFILE, ZPF_TEXT("Too many open files")},
      {ETXTBSY, ZPF_TEXT("Text file busy")},
      {EFBIG, ZPF_TEXT("File too large")},
      {ENOSPC, ZPF_TEXT("No space left on device")},
      {EROFS, ZPF_TEXT("Read-only file system")},
      {EMLINK, ZPF_TEXT("Too many links")},
      {ENAMETOOLONG, ZPF_TEXT("File name too long")},
      {ENOTEMPTY, ZPF_TEXT("Directory not empty")},
      {ELOOP, ZPF_TEXT("Too many levels of symbolic links")},
      {EDQUOT, ZPF_TEXT("Disk quota exceeded")},
      {ENOTSUP, ZPF_TEXT("Operation not supported")},
      {EOPNOTSUPP, ZPF_TEXT("Operation not supported")},
  };
  for (const auto &word : words)
    if (word.error == error)
      return t(word.text);
  return std::strerror(error);
}
inline std::string user_error(int error) {
  return error_text(error, user_text());
}
// A size as upstream's AddSizeValue gives it: "N bytes", and from 1 KiB on,
// " : " and the size in KiB, MiB (from 10 MiB) or GiB (from 10 GiB),
// truncated; the units in t's words.
inline std::string size_text(uint64_t value, const Text &t) {
  auto text = t(ZPF_TEXT("{0} bytes"));
  const auto at = text.find("{0}");
  if (at != std::string::npos)
    text.replace(at, 3, std::to_string(value));
  if (value >= (1 << 10)) {
    const char *unit = ZPF_TEXT("%1 KiB");
    if (value >= (uint64_t(10) << 30)) {
      value >>= 30;
      unit = ZPF_TEXT("%1 GiB");
    } else if (value >= (uint64_t(10) << 20)) {
      value >>= 20;
      unit = ZPF_TEXT("%1 MiB");
    } else
      value >>= 10;
    text += " : " + t(unit, std::to_string(value).c_str());
  }
  return text;
}

// A size in 7-Zip's own units, its progress window's (ProgressDialog2.cpp):
// bytes below 100000, then KB, MB and GB, each from 100000 of the smaller
// unit, truncated; the units in t's words.
inline std::string unit_size(uint64_t n, const Text &t) {
  if (n >= (uint64_t(100000) << 20))
    return t(ZPF_TEXT("%1 GB"), std::to_string(n >> 30).c_str());
  if (n >= (uint64_t(100000) << 10))
    return t(ZPF_TEXT("%1 MB"), std::to_string(n >> 20).c_str());
  if (n >= 100000)
    return t(ZPF_TEXT("%1 KB"), std::to_string(n >> 10).c_str());
  return std::to_string(n);
}

// A number as upstream's ConvertSizeToString shows it: groups of three
// digits with a space between them, in every language. The first form
// writes it into out, which has room for 26 characters, without a NUL, and
// gives its length; it allocates nothing.
inline size_t grouped(uint64_t n, char *out) noexcept {
  char digits[20];
  size_t count = 0, size = 0;
  do
    digits[count++] = static_cast<char>('0' + n % 10);
  while (n /= 10);
  while (count) {
    out[size++] = digits[--count];
    if (count && count % 3 == 0)
      out[size++] = ' ';
  }
  return size;
}
inline std::string grouped(uint64_t n) {
  char out[26];
  return std::string(out, grouped(n, out));
}
// Upstream's way of shortening a long name (the favourites menu, the
// overwrite question, GetQuotedReducedString): longer than max UTF-16 units,
// as Windows counts them, it keeps its first head units and its last
// max - head, joined by " ... ". A character outside the BMP (two units) is
// never cut in half: the side it would be cut on leaves it out. s is UTF-8.
inline std::string reduced(const std::string &s, size_t max, size_t head) {
  size_t total = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    const unsigned c = static_cast<unsigned char>(s[i]);
    if ((c & 0xc0) != 0x80)
      total += c >= 0xf0 ? 2 : 1;
  }
  if (total <= max)
    return s;
  const size_t tail = total - (max - head);
  size_t units = 0, headEnd = s.size(), tailStart = s.size();
  for (size_t i = 0; i < s.size(); ++i) {
    const unsigned c = static_cast<unsigned char>(s[i]);
    if ((c & 0xc0) == 0x80)
      continue;
    const size_t width = c >= 0xf0 ? 2 : 1;
    if (headEnd == s.size() && units + width > head)
      headEnd = i;
    if (units >= tail) {
      tailStart = i;
      break;
    }
    units += width;
  }
  return s.substr(0, headEnd) + " ... " + s.substr(tailStart);
}
// The most text from an archive a frontend is given: 128 KiB of UTF-8, the
// smallest round size above upstream's own bound on the names it lists (a
// path of 32,768 characters or more is listed as [LONG_PATH_FILE_n], a 7z
// name of 16,383 UTF-16 units or more under the archive's name). Longer, an
// item path is refused (ZPFM_ERR_NAME_TOO_LONG); any other text, a value,
// message or report line, is cut there on a whole character and " ..."
// follows (DIVERGENCES.md).
constexpr size_t kArchiveTextMax = size_t(1) << 17;
// archive_text's cut of the size bytes at s, without making it: the bytes
// kept, fewer than size when it is cut (and " ..." follows). Allocates
// nothing.
inline size_t archive_cut(const char *s, size_t size) noexcept {
  if (size <= kArchiveTextMax)
    return size;
  size_t n = kArchiveTextMax;
  while (n && (static_cast<unsigned char>(s[n]) & 0xc0) == 0x80)
    --n;
  return n;
}
inline std::string archive_text(std::string s) {
  const size_t n = archive_cut(s.data(), s.size());
  if (n == s.size())
    return s;
  s.resize(n);
  return s + " ...";
}
// The buffer convention (zpfm_text.h): text and its NUL when capacity holds
// them; otherwise an empty text and nothing of text, so a buffer too small
// never holds a shorter text that could pass for the answer. Returns the bytes
// text needs with its NUL. Allocates nothing.
inline int64_t copyText(const char *text, size_t size, char *out, int64_t capacity) noexcept {
  if (out && capacity > 0) {
    const bool fits = size < static_cast<uint64_t>(capacity);
    if (fits)
      std::memcpy(out, text, size);
    out[fits ? size : 0] = 0;
  }
  return int64_t(size) + 1;
}
inline int64_t copyText(const std::string &text, char *out, int64_t capacity) {
  return copyText(text.data(), text.size(), out, capacity);
}
// The barrier of a C entry point that gives a text in the buffer convention
// (zpfm_text.h): a negative capacity, or a buffer missing for a positive one,
// is an invalid argument; otherwise make()'s text is copied, or the exception
// it throws classified (zpf::entry).
template <class Make> int64_t text_entry(char *out, int64_t capacity, Make &&make) noexcept {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return entry([&]() -> int64_t { return copyText(make(), out, capacity); });
}
// The absolute form of path, relative to base (an absolute folder) unless it
// is absolute itself, with "." and ".." parts and repeated separators resolved
// by name, as upstream's GetFullPath does (zpf_navigation_absolute).
inline std::string absolute_path(const std::string &base, const std::string &path) {
  const std::string joined = !path.empty() && path[0] == '/' ? path : base + "/" + path;
  std::vector<std::string> parts;
  size_t at = 0;
  while (at <= joined.size()) {
    size_t end = joined.find('/', at);
    if (end == std::string::npos)
      end = joined.size();
    const std::string part = joined.substr(at, end - at);
    if (part == "..") {
      if (!parts.empty())
        parts.pop_back();
    } else if (!part.empty() && part != ".")
      parts.push_back(part);
    at = end + 1;
  }
  std::string result;
  for (const auto &part : parts)
    result += "/" + part;
  return result.empty() ? "/" : result;
}
// Upstream's Trim (UString::Trim, MyString.cpp): spaces, tabs and line feeds
// at both ends; a carriage return stays.
inline std::string trimmed(std::string_view s) {
  const auto first = s.find_first_not_of(" \t\n");
  if (first == std::string_view::npos)
    return {};
  return std::string(s.substr(first, s.find_last_not_of(" \t\n") - first + 1));
}

// Whether text holds a letter of a right-to-left script: Hebrew, Arabic and
// the scripts up to U+08FF, their presentation forms, and the right-to-left
// blocks past the BMP. text is UTF-8.
// ponytail: blocks, not the UCD's Bidi_Class (a block's few neutral marks
// count too); a right-to-left script outside them wants its block added.
inline bool right_to_left(std::string_view text) {
  for (size_t i = 0; i < text.size();) {
    const unsigned c = static_cast<unsigned char>(text[i]);
    const size_t n = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
    char32_t u = n == 4 ? c & 7 : n == 3 ? c & 15 : n == 2 ? c & 31 : c;
    for (size_t k = 1; k < n && i + k < text.size(); ++k)
      u = (u << 6) | (static_cast<unsigned char>(text[i + k]) & 63);
    if ((u >= 0x590 && u <= 0x8ff) || (u >= 0xfb1d && u <= 0xfdff) || (u >= 0xfe70 && u <= 0xfeff) ||
        (u >= 0x10800 && u <= 0x10fff) || (u >= 0x1e800 && u <= 0x1efff))
      return true;
    i += n;
  }
  return false;
}
// Data (a path, a size, a date) placed among words: inside a left-to-right
// isolate (U+2066 ... U+2069) when the words are right to left, so their
// letters do not reorder its digits and slashes ("2026-12-14" shown as
// "14-12-2026", a path's first '/' at its right end); as it is otherwise,
// a left-to-right language's text unchanged.
inline std::string isolated(const std::string &data, std::string_view words) {
  return right_to_left(words) ? "\u2066" + data + "\u2069" : data;
}
// Words with their %1 and %2 filled in one pass by data (isolated). Right to
// left words that begin with a value, after any spaces, begin with a
// right-to-left mark (U+200F): Pango takes a line's direction from its first
// letter, isolated ones included, so "%1 available" would be laid out left to
// right.
inline std::string filled(const std::string &words, const std::string &first,
                          const std::string &second = {}) {
  std::string text;
  for (size_t i = 0; i < words.size(); ++i)
    if (words[i] == '%' && i + 1 < words.size() && (words[i + 1] == '1' || words[i + 1] == '2'))
      text += isolated(words[++i] == '1' ? first : second, words);
    else
      text += words[i];
  const size_t start = text.find_first_not_of(' ');
  return right_to_left(words) && start != std::string::npos && text.compare(start, 3, "\u2066") == 0
             ? "\u200f" + text
             : text;
}
} // namespace zpf
