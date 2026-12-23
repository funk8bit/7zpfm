// Text and upstream's strings (os_edge.hpp holds the system's edge).
//
// A text is the UTF-8 form of upstream's UString, its escape characters kept
// as characters (os_edge.hpp), so the two convert into each other without
// loss. Upstream's own ConvertUTF8ToUnicode and ConvertUnicodeToUTF8 take the
// system's bytes on Linux instead (they turn an escape character into its
// byte and back), and so does an FString: port code converts through these
// helpers only, and os_edge_check fails on any other use.
#pragma once
#include "os_edge.hpp"
#include "../../../vendor/7zip/CPP/Common/MyString.h"
#include "../../../vendor/7zip/CPP/Common/UTFConvert.h"
#include <string>

namespace zpf {
// The UString of a text (up to a NUL). Throws upstream's allocation failure.
inline UString wide(const std::string &text) {
  UString u;
  ConvertUTF8ToUnicode_Flags(AString(text.c_str()), u,
                             Z7_UTF_FLAG_FROM_UTF8_USE_ESCAPE | Z7_UTF_FLAG_FROM_UTF8_SURROGATE_ERROR);
  return u;
}
namespace detail {
// The strings utf8 and utf8_name convert through, one of each per thread.
// Upstream's conversion takes a UString and writes an AString, and assigning
// or writing either keeps a buffer that fits, so a conversion allocates only
// the string it returns, a short one nothing (std::string holds it inline).
// A failed growth throws and leaves the string usable.
// ponytail: each thread keeps room for its longest conversion until it ends
// (on the main thread, the longest comment or path it read); if that ever
// matters, convert an input past a bound into strings of its own.
inline AString &utf8_scratch() {
  thread_local AString a;
  return a;
}
inline const UString &wide_scratch(const wchar_t *u) {
  thread_local UString w;
  w = u;
  return w;
}
} // namespace detail

// The text of a UString. A lone surrogate (a name from a Windows archive)
// becomes U+FFFD, as upstream's macOS build gives it: a text is UTF-8.
inline std::string utf8(const UString &u) {
  AString &a = detail::utf8_scratch();
  ConvertUnicodeToUTF8_Flags(u, a, Z7_UTF_FLAG_TO_UTF8_SURROGATE_ERROR);
  return std::string(a.Ptr(), a.Len());
}
inline std::string utf8(const wchar_t *u) {
  return u ? utf8(detail::wide_scratch(u)) : std::string();
}

// An archive member's name as the listing gives it (archive_names.hpp): as
// utf8, but a lone surrogate is its three bytes of generalised UTF-8, which no
// text holds, so the identity keeps the name as stored. Shown and written
// only through archive_names.hpp.
inline std::string utf8_name(const UString &u) {
  AString &a = detail::utf8_scratch();
  ConvertUnicodeToUTF8_Flags(u, a, 0);
  return std::string(a.Ptr(), a.Len());
}
inline std::string utf8_name(const wchar_t *u) {
  return u ? utf8_name(detail::wide_scratch(u)) : std::string();
}
// utf8 and utf8_name written into a string the caller keeps, its room reused:
// nothing is allocated once the text fits. append_utf8 adds utf8(u) to out;
// assign_utf8 makes out utf8(u), every unit of u's length; assign_utf8_name
// makes out utf8_name(u). A null u is the empty text. A failed growth throws
// and leaves out as it was.
inline void assign_utf8(std::string &out, const UString &u) {
  AString &a = detail::utf8_scratch();
  ConvertUnicodeToUTF8_Flags(u, a, Z7_UTF_FLAG_TO_UTF8_SURROGATE_ERROR);
  out.assign(a.Ptr(), a.Len());
}
inline void append_utf8(std::string &out, const wchar_t *u) {
  if (!u)
    return;
  AString &a = detail::utf8_scratch();
  ConvertUnicodeToUTF8_Flags(detail::wide_scratch(u), a, Z7_UTF_FLAG_TO_UTF8_SURROGATE_ERROR);
  out.append(a.Ptr(), a.Len());
}
inline void assign_utf8_name(std::string &out, const wchar_t *u) {
  if (!u) {
    out.clear();
    return;
  }
  AString &a = detail::utf8_scratch();
  ConvertUnicodeToUTF8_Flags(detail::wide_scratch(u), a, 0);
  out.assign(a.Ptr(), a.Len());
}
// The length of utf8(u), counted without making it, as upstream counts it
// before converting (Utf16_To_Utf8_Calc, file-static in UTFConvert.cpp; utf8's
// flag does not change the count): a pair of surrogates is 4 bytes, a lone one
// 3 (U+FFFD); a unit past U+FFFF 4 to 6, and past 0x7FFFFFFF 4.
inline size_t utf8_size(const wchar_t *u) noexcept {
  size_t size = 0;
  for (; u && *u; ++u) {
    const UInt32 c = (UInt32)*u;
    if (c < 0x80)
      size += 1;
    else if (c < 0x800)
      size += 2;
    else if ((c & 0xfffff800) == 0xd800) {
      if (c < 0xdc00 && (UInt32)u[1] >= 0xdc00 && (UInt32)u[1] < 0xe000)
        ++u, size += 1;
      size += 3;
    } else if (c < ((UInt32)1 << 16))
      size += 3;
    else if (c < ((UInt32)1 << 21))
      size += 4;
    else if (c < ((UInt32)1 << 26))
      size += 5;
    else if (c < ((UInt32)1 << 31))
      size += 6;
    else
      size += 4;
  }
  return size;
}
// The UString of a name archiveParts gives: as wide, but a lone surrogate's
// three bytes are that surrogate again, the name as stored.
inline UString wide_name(const std::string &text) {
  UString u;
  ConvertUTF8ToUnicode_Flags(AString(text.c_str()), u, Z7_UTF_FLAG_FROM_UTF8_USE_ESCAPE);
  return u;
}

// Upstream's own reading of bytes that need not be text (a damaged settings
// line): each byte that is not UTF-8 escaped, on Linux an escape character's
// bytes too, as fs2us reads a name.
inline UString wide_bytes(const AString &bytes) {
  UString u;
  ConvertUTF8ToUnicode(bytes, u);
  return u;
}

// Upstream's own writing of a UString as bytes, as us2fs writes a name: for
// a file whose lines name files (descript.ion), read by wide_bytes.
inline AString utf8_bytes(const UString &u) {
  AString a;
  ConvertUnicodeToUTF8(u, a);
  return a;
}

namespace os {
// The FString (the system's bytes) of a text, and the text of one.
inline FString fstring(const std::string &text) {
  return FString(native(text).c_str());
}
inline std::string text(const FString &name) {
  return text(name.Ptr(), name.Len());
}
} // namespace os
} // namespace zpf
