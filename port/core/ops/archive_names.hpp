// Archive member identities are not filesystem paths. %00 denotes the raw
// empty component (the leading-slash branch), %2E and %2E%2E a member named
// "." or "..", so no part of an identity is a path step; percent bytes are
// escaped first, and a '/' inside a member's own name (a Finder name on an
// HFS+ image, a crafted WIM) is %2F, so a '/' of an identity always separates
// two members' names. An identity is decoded only into its parts
// (archiveParts), never into one string a consumer would split again; the
// escapes are spelled in this file alone. A lone surrogate in a name is
// %ED%xx%xx (archiveSurrogate).
#pragma once
#include "../os/os_edge.hpp"
#include <string>
#include <string_view>
#include <vector>
namespace zpf {
// A lone UTF-16 surrogate in a member's name (half of a pair, as an archive
// made on Windows from a damaged name holds) is, in the name's text
// (utf8_name), the three bytes generalised UTF-8 gives it: ED, A0-BF, 80-BF,
// which no UTF-8 text holds. Its identity spells them %ED%xx%xx, in upper
// case; it is shown as U+FFFD, as upstream's macOS build gives it, and
// written as upstream's extraction writes it (archiveSurrogatesAs). Returns
// the length of such a half at position at in s, or 0.
inline size_t archiveSurrogate(std::string_view s, size_t at) {
  const auto byte = [&](size_t i) {
    return static_cast<unsigned char>(s[i]);
  };
  return at + 3 <= s.size() && byte(at) == 0xED && (byte(at + 1) & 0xE0) == 0xA0 &&
                 (byte(at + 2) & 0xC0) == 0x80
             ? 3
             : 0;
}
// A member's name as one component of an identity, added to out: nothing is
// allocated once out has room.
inline void appendArchiveComponent(std::string_view raw, std::string &out) {
  if (raw.empty()) {
    out += "%00";
    return;
  }
  if (raw == "." || raw == "..") {
    out += raw == "." ? "%2E" : "%2E%2E";
    return;
  }
  static const char hex[] = "0123456789ABCDEF";
  for (size_t i = 0; i < raw.size(); ++i) {
    if (archiveSurrogate(raw, i)) {
      for (size_t k = i; k < i + 3; ++k) {
        const auto b = static_cast<unsigned char>(raw[k]);
        out += {'%', hex[b >> 4], hex[b & 15]};
      }
      i += 2;
      continue;
    }
    const char c = raw[i];
    if (c == '%')
      out += "%25";
    else if (c == '/')
      out += "%2F";
    else
      out += c;
  }
}
inline std::string archiveComponent(const std::string &raw) {
  std::string out;
  appendArchiveComponent(raw, out);
  return out;
}
// Each lone surrogate of a name's text as a text gives it: U+FFFD shown, or as
// upstream's extraction writes it (U+FFFD on macOS, which takes only UTF-8
// names; on Linux its three bytes, in a text their escape characters).
inline std::string archiveSurrogatesAs(const std::string &part, bool written) {
  std::string out;
  for (size_t i = 0; i < part.size(); ++i) {
    if (!archiveSurrogate(part, i)) {
      out += part[i];
      continue;
    }
#ifdef __APPLE__
    (void)written;
    out += "\xEF\xBF\xBD";
#else
    out += written ? os::text(part.data() + i, 3) : std::string("\xEF\xBF\xBD");
#endif
    i += 2;
  }
  return out;
}
// Whether the identity is the leading-'/' branch (its first component %00).
inline bool archiveBranch(const std::string &id) {
  return id.compare(0, 3, "%00") == 0 && (id.size() == 3 || id[3] == '/');
}
inline bool archiveComponentRaw(const std::string &id, std::string &raw) {
  raw.clear();
  if (id == "%00")
    return true;
  if (id == "%2E" || id == "%2E%2E") {
    raw = id == "%2E" ? "." : "..";
    return true;
  }
  if (id.empty())
    return false;
  for (size_t i = 0; i < id.size(); ++i) {
    if (id[i] == '/')
      return false; // a separator, never inside one component
    if (id[i] == '%') {
      if (!id.compare(i, 3, "%25"))
        raw += '%';
      else if (!id.compare(i, 3, "%2F"))
        raw += '/';
      else if (!id.compare(i, 3, "%ED") && i + 9 <= id.size()) {
        // A lone surrogate, spelled only as archiveComponent spells it.
        const auto digit = [&](size_t at) {
          const char c = id[at];
          return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        };
        std::string bytes(3, '\0');
        for (size_t k = 0; k < 3; ++k) {
          const size_t at = i + 3 * k;
          if (id[at] != '%' || digit(at + 1) < 0 || digit(at + 2) < 0)
            return false;
          bytes[k] = char(digit(at + 1) * 16 + digit(at + 2));
        }
        // A pair is one character (utf8_name gives it four bytes): a low half
        // right after a high one is no name's spelling.
        const bool low = (static_cast<unsigned char>(bytes[1]) & 0xF0) == 0xB0;
        if (!archiveSurrogate(bytes, 0) || (low && raw.size() >= 3 && archiveSurrogate(raw, raw.size() - 3) &&
                                            (static_cast<unsigned char>(raw[raw.size() - 2]) & 0xF0) == 0xA0))
          return false;
        raw += bytes;
        i += 6;
      } else
        return false;
      i += 2;
    } else
      raw += id[i];
  }
  return true;
}
// An identity's members' names, each decoded (one may hold '/'), outermost
// first; the leading-'/' branch is a first part "". False for a form that is
// not an identity: an empty component other than that %00, a literal "." or
// ".." (a path step, never a member's name: %2E, %2E%2E), or an escape not
// spelled as archiveComponent spells it. ':' and '\\' are ordinary name bytes on
// POSIX, kept literally as upstream keeps them there.
inline bool archiveParts(const std::string &id, std::vector<std::string> &parts) {
  parts.clear();
  size_t start = 0;
  for (;;) {
    const auto end = id.find('/', start);
    const auto part = id.substr(start, end == std::string::npos ? end : end - start);
    std::string raw;
    if (part == "." || part == ".." || !archiveComponentRaw(part, raw))
      return false;
    if (raw.empty() && (start != 0 || part != "%00"))
      return false;
    parts.push_back(std::move(raw));
    if (end == std::string::npos)
      break;
    start = end + 1;
  }
  return true;
}
// An identity as one path, for code that joins it to a stage or compares it
// with what a stage holds: its names joined with '/', a '/' inside a name
// written '_' as upstream's extraction writes it (ReplaceIncorrectChars), so
// each '/' of the result separates two names, as a path's do; the leading-'/'
// branch's empty first part is dropped, and "." and ".." names are kept for
// the caller's own rules (archiveWrittenPath drops them). False when id is
// not an identity.
inline bool archiveJoinedPath(const std::string &id, std::string &out) {
  std::vector<std::string> parts;
  out.clear();
  if (!archiveParts(id, parts))
    return false;
  for (auto &part : parts) {
    if (part.empty())
      continue; // the branch
    for (char &c : part)
      if (c == '/')
        c = '_';
    out += (out.empty() ? "" : "/") + archiveSurrogatesAs(part, true);
  }
  return true;
}
// The one display rule for an item's identity: one member's name as it is
// (upstream's Name column shows "a/b.txt"); in a path of several, each name
// but the last with its '/' shown as '_', as upstream's address and Flat
// View's Path Prefix show a folder (NormalizeSlashes_in_FileName_for_OsPath);
// the leading-'/' branch as "/".
inline std::string archiveShown(const std::vector<std::string> &parts) {
  std::string out;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i == 0 && parts[i].empty()) {
      out = "/";
      continue;
    }
    std::string part = archiveSurrogatesAs(parts[i], false);
    if (i + 1 < parts.size())
      for (char &c : part)
        if (c == '/')
          c = '_';
    if (!out.empty() && out.back() != '/')
      out += '/';
    out += part;
  }
  return out;
}
inline std::string archiveShown(const std::string &id) {
  std::vector<std::string> parts;
  return archiveParts(id, parts) ? archiveShown(parts) : id;
}
// An identity as part of a folder's path, an address: each name with its '/'
// shown as '_', as upstream's address shows every folder of it
// (GetDirPath_as_Prefix); the leading-'/' branch as "/".
inline std::string archiveShownPath(const std::string &id) {
  std::vector<std::string> parts;
  if (!archiveParts(id, parts))
    return id;
  for (auto &part : parts)
    for (char &c : part)
      if (c == '/')
        c = '_';
  return archiveShown(parts);
}
// The path upstream's extraction writes an item at on Linux and macOS
// (ExtractingFilePath.cpp, Correct_FsPath, each part by Correct_PathPart):
// a '/' inside a member's name is written '_' (ReplaceIncorrectChars), an
// empty, "." or ".." part is dropped, and a file whose own name is dropped is
// written "_". It never steps out of the folder it is written in: an item is
// joined to a filesystem path only in this form (archive_names_test checks it
// against upstream's).
inline std::string archiveWrittenPath(const std::vector<std::string> &parts, bool file) {
  std::string out;
  for (size_t i = 0; i < parts.size(); ++i) {
    std::string part = archiveSurrogatesAs(parts[i], true);
    for (char &c : part)
      if (c == '/')
        c = '_';
    if (part == "." || part == "..")
      part.clear();
    if (part.empty() && file && i + 1 == parts.size())
      part = "_";
    if (!part.empty())
      out += (out.empty() ? "" : "/") + part;
  }
  return out.empty() && file ? "_" : out;
}
// The written path of an identity; false when it is not one.
inline bool archiveWrittenPath(const std::string &id, bool file, std::string &out) {
  std::vector<std::string> parts;
  if (!archiveParts(id, parts))
    return false;
  out = archiveWrittenPath(parts, file);
  return true;
}
// The identity of a path whose '/' separates members' names (a typed path, a
// path upstream gives, a filesystem path): its names each escaped. Written
// over out (not raw), its room kept.
inline void assignArchivePathIdentity(std::string_view raw, std::string &out) {
  out.clear();
  size_t start = 0;
  for (;;) {
    auto end = raw.find('/', start);
    appendArchiveComponent(raw.substr(start, end == std::string_view::npos ? end : end - start), out);
    if (end == std::string_view::npos)
      break;
    out += '/';
    start = end + 1;
  }
}
inline std::string archivePathIdentity(const std::string &raw) {
  std::string out;
  assignArchivePathIdentity(raw, out);
  return out;
}
} // namespace zpf
