// What each archive format offers in Add to Archive, in one table for the
// dialog's model (compress_zpfm.cpp) and the run that checks what it is given
// (archive_run_zpfm.cpp): the update modes, where the path mode applies, volumes,
// and the Options dialog's controls.
#ifndef ZPF_COMPRESS_CAPS_HPP
#define ZPF_COMPRESS_CAPS_HPP
#include "../../abi/archive/zpfm_compress_advanced.h"
#include <cstdint>
#include <string_view>

namespace zpf {
// This machine's memory in bytes, as upstream's NSystem::GetRamSize reads it
// (compress_zpfm.cpp); 0 when it cannot be told.
int64_t hardware_ram();
// The formats Add to Archive writes (upstream's dialog lists the same).
inline bool writes(std::string_view f) {
  return f == "7z" || f == "zip" || f == "gzip" || f == "bzip2" || f == "xz" || f == "tar" || f == "wim";
}
// Supported update modes, bit (1 << mode): all four for every format, as
// upstream's dialog offers them (CompressDialog.cpp). What a format then
// does is its handler's: gzip and bzip2 write one item, xz at most one.
inline int64_t update_modes(std::string_view f) {
  return writes(f) ? 15 : 0;
}
// Formats that store folders, where the path mode applies; the others keep
// the file's name, whatever path mode is chosen.
inline bool path_modes(std::string_view f) {
  return f == "7z" || f == "zip" || f == "tar" || f == "wim";
}
// Split to volumes: every format, as upstream's update writes any of them
// through its volume stream (Update.cpp).
inline bool volumes(std::string_view f) {
  return writes(f);
}
// The tar dialect as the tar handler reads its method: "posix" or "pax", in
// any case (TarHandler.cpp).
inline bool posix_tar(std::string_view f, std::string_view method) {
  const auto is = [&](std::string_view word) {
    if (method.size() != word.size())
      return false;
    for (size_t i = 0; i < word.size(); ++i)
      if ((method[i] | 32) != word[i])
        return false;
    return true;
  };
  return f == "tar" && (is("posix") || is("pax"));
}
// The time precisions a format lists, bit (1 << p) in upstream's numbers
// (0 100 ns Windows, 1 1 s Unix, 2 2 s DOS, 3 1 ns Linux): its handler's
// flags (Get_TimePrecFlags; tar's whatever its method), and its default
// (Get_DefaultTimePrec: Unix for tar and gzip, else Windows).
inline int64_t time_precisions(std::string_view f) {
  if (f == "7z" || f == "wim")
    return 1;
  if (f == "zip")
    return 1 | 2 | 4;
  if (f == "tar")
    return 1 | 2 | 8;
  if (f == "gzip")
    return 2;
  return 0;
}
inline int64_t default_precision(std::string_view f) {
  return f == "tar" || f == "gzip" ? 1 : 0;
}
// The formats whose links can be stored as links (kSymLinks), and whose hard
// links can (kHardLinks).
inline bool stores_links(std::string_view f) {
  return f == "tar" || f == "wim";
}
// The time precisions offered, bit (1 << precision), as ZpfArchiveAdvanced
// numbers them (upstream's number plus one); 0 (the default) always.
inline int64_t advanced_precisions(std::string_view f, std::string_view) {
  return 1 | (time_precisions(f) << 1);
}
// The Options dialog's controls that can be chosen for a format, its method
// and the chosen precision (ZpfArchiveAdvanced's numbers), as upstream's
// SetTimeMAC allows them.
inline int64_t advanced_caps(std::string_view f, std::string_view method, int64_t precision) {
  int64_t caps = 0;
  if (stores_links(f))
    caps |= ZPF_ADVANCED_SYMLINKS | ZPF_ADVANCED_HARDLINKS;
  if (f == "7z" || f == "zip" || f == "tar" || f == "wim" || f == "gzip")
    caps |= ZPF_ADVANCED_MTIME | ZPF_ADVANCED_PRECISION;
  // ZIP stores access and creation times only in its Windows (NTFS) field,
  // its default precision; tar an access time only in its POSIX form.
  const bool windowsTimes = f == "7z" || f == "wim" || (f == "zip" && precision <= 1);
  if (windowsTimes || posix_tar(f, method))
    caps |= ZPF_ADVANCED_ATIME;
  if (windowsTimes)
    caps |= ZPF_ADVANCED_CTIME;
#ifdef __linux__
  // O_NOATIME (open_preserving_atime) exists on Linux only.
  caps |= ZPF_ADVANCED_PRESERVE_ATIME;
#endif
  return caps;
}
} // namespace zpf
#endif
