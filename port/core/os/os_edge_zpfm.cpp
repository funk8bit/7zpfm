// The operating system's edge for the frontends' own calls (zpfm_text.h):
// the same mapping as port code's, os_edge.hpp.
#include "os_edge.hpp"
#include "../../abi/text/zpfm_text.h"
#include "../ops/exception_barrier.hpp"
#include "system_result.hpp"
#include <cerrno>
#include <cstring>
#include <sys/stat.h>

namespace {
// A result of size bytes and its NUL, written by write when out holds it.
template <class Write> int64_t written(size_t size, char *out, int64_t capacity, Write write) {
  if (out && capacity > 0) {
    if (size < size_t(capacity))
      out[write(out)] = 0;
    else
      out[0] = 0;
  }
  return int64_t(size) + 1;
}
} // namespace

extern "C" int64_t zpf_os_native(const char *text, char *out, int64_t capacity) {
  if (!text || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  const size_t n = std::strlen(text);
  size_t size = 0;
  if (zpf::os::own_native(text, n))
    size = n;
  else {
    // Each escape character is one byte: count them without writing.
    const auto *b = reinterpret_cast<const unsigned char *>(text);
    for (size_t i = 0; i < n; ++size)
      i += n - i >= 3 && zpf::os::escape_char(b + i) && (b[i + 2] & 0xc0) == 0x80 ? 3 : 1;
  }
  return written(size, out, capacity, [&](char *to) { return zpf::os::write_native(text, n, to); });
}

extern "C" int64_t zpf_os_text(const char *native, char *out, int64_t capacity) {
  if (!native || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  const size_t n = std::strlen(native);
  size_t size = 0;
  zpf::os::each_text(native, n, [&](const char *, size_t piece) { size += piece; });
  return written(size, out, capacity, [&](char *to) {
    size_t at = 0;
    zpf::os::each_text(native, n, [&](const char *piece, size_t length) {
      std::memcpy(to + at, piece, length);
      at += length;
    });
    return at;
  });
}

extern "C" int64_t zpf_os_stamp(const char *path, ZpfPathStamp *stamp, int64_t *error) {
  return zpf::entry([&]() -> int64_t {
    if (!path || !stamp || stamp->struct_size != int64_t(sizeof(*stamp)) || !error)
      return ZPFM_ERR_INVALID_ARG;
    *error = 0;
    struct stat st{};
    if (zpf::os::lstat(path, &st)) {
      const int why = errno;
      *error = why;
      return why == ENOENT || why == ENOTDIR ? 0 : zpf::system_result(ZPFM_ERR_INTERNAL, why);
    }
    stamp->device = int64_t(st.st_dev);
    stamp->inode = int64_t(st.st_ino);
    stamp->mode = int64_t(st.st_mode);
    stamp->size = int64_t(st.st_size);
#ifdef __APPLE__
    stamp->modified_seconds = st.st_mtimespec.tv_sec;
    stamp->modified_nanos = st.st_mtimespec.tv_nsec;
    stamp->changed_seconds = st.st_ctimespec.tv_sec;
    stamp->changed_nanos = st.st_ctimespec.tv_nsec;
#else
    stamp->modified_seconds = st.st_mtim.tv_sec;
    stamp->modified_nanos = st.st_mtim.tv_nsec;
    stamp->changed_seconds = st.st_ctim.tv_sec;
    stamp->changed_nanos = st.st_ctim.tv_nsec;
#endif
    return 1;
  });
}
