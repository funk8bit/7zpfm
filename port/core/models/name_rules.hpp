// The rules of zpf_name_check (zpfm_naming.h), with no upstream code, for the
// core's own callers that are built alone (mutate_zpfm.cpp in its native
// tests). Out of memory is thrown.
#pragma once
#include "../../abi/naming/zpfm_naming.h"
#include <algorithm>
#include <cstddef>
#include <string>
namespace zpf {
inline bool valid_utf8(const unsigned char *p, size_t n) {
  size_t i = 0;
  while (i < n) {
    const unsigned c = p[i];
    size_t extra = 0;
    unsigned min = 0;
    if (c < 0x80) {
      ++i;
      continue;
    }
    if (c >= 0xc2 && c <= 0xdf) {
      extra = 1;
      min = 0x80;
    } else if (c >= 0xe0 && c <= 0xef) {
      extra = 2;
      min = 0x800;
    } else if (c >= 0xf0 && c <= 0xf4) {
      extra = 3;
      min = 0x10000;
    } else {
      return false;
    }
    if (n - i <= extra)
      return false;
    unsigned value = c & (0x3f >> extra);
    for (size_t k = 1; k <= extra; ++k) {
      if ((p[i + k] & 0xc0) != 0x80)
        return false;
      value = (value << 6) | (p[i + k] & 0x3f);
    }
    if (value < min || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff))
      return false;
    i += extra + 1;
  }
  return true;
}
inline int64_t name_component(const std::string &part, bool path) {
  if (part.empty())
    return path ? ZPF_NAME_SEPARATOR : ZPF_NAME_EMPTY;
  if (part == "." || part == "..")
    return ZPF_NAME_DOT;
  return 0;
}
// zpf_name_check's reasons for text of length bytes; rules already checked.
inline int64_t name_reasons(const char *text, size_t length, int64_t rules) {
  const std::string name(text, length);
  if (name.empty())
    return ZPF_NAME_EMPTY;
  int64_t reasons = 0;
  if (name.find('\0') != std::string::npos)
    reasons |= ZPF_NAME_NUL;
  if ((rules & (ZPF_NAME_NO_BACKSLASH | ZPF_NAME_ARCHIVE)) && name.find('\\') != std::string::npos)
    reasons |= ZPF_NAME_BACKSLASH;
  if (rules & ZPF_NAME_ARCHIVE) {
    if (name.find(':') != std::string::npos)
      reasons |= ZPF_NAME_COLON;
    for (const unsigned char c : name) {
      if ((c < 0x20 && c != 0) || c == 0x7f)
        reasons |= ZPF_NAME_CONTROL;
    }
    if (!valid_utf8(reinterpret_cast<const unsigned char *>(name.data()), name.size()))
      reasons |= ZPF_NAME_ENCODING;
  }
  if (rules & ZPF_NAME_ABSOLUTE) {
    if (name.front() != '/')
      reasons |= ZPF_NAME_RELATIVE;
    size_t start = 0;
    while (start <= name.size()) {
      const size_t end = std::min(name.find('/', start), name.size());
      const std::string part = name.substr(start, end - start);
      // Repeated separators name the same directory; only dot components are refused.
      if (!part.empty())
        reasons |= name_component(part, true);
      start = end + 1;
    }
  } else if (rules & ZPF_NAME_PATH) {
    size_t start = 0;
    while (start <= name.size()) {
      const size_t end = std::min(name.find('/', start), name.size());
      reasons |= name_component(name.substr(start, end - start), true);
      start = end + 1;
    }
  } else {
    if (name.find('/') != std::string::npos)
      reasons |= ZPF_NAME_SEPARATOR;
    reasons |= name_component(name, false);
  }
  return reasons;
}
} // namespace zpf
