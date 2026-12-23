// Port hooks called from the patched upstream CPP/7zip/Common/FileStreams.cpp
// (port/patches/CPP/7zip/Common/FileStreams.cpp.patch). A stream's creation
// time is the native birth time, never the inode change time; ZIP re-queries
// stream properties after Agent enumeration.
#pragma once

#include "../os/native_stat.hpp"

#include "../../../vendor/7zip/CPP/Windows/FileIO.h"
#include "../../../vendor/7zip/CPP/Windows/PropVariant.h"
#include "../../../vendor/7zip/CPP/Windows/TimeUtils.h"

namespace zpf {

namespace detail {
// Legal pointer-to-member access to the protected native descriptor: no cast
// of a base object to a derived object and no guessed layout.
struct NativeFileHandle : NWindows::NFile::NIO::CFileBase {
  static int get(const NWindows::NFile::NIO::CFileBase &file) {
    const int NWindows::NFile::NIO::CFileBase::*member = &NativeFileHandle::_handle;
    return file.*member;
  }
};
} // namespace detail

inline bool stream_birth_time(const NWindows::NFile::NIO::CFileBase &file, CFiTime &time) {
  timespec birth{};
  if (!fd_birthtime(detail::NativeFileHandle::get(file), birth))
    return false;
  time = {birth.tv_sec, birth.tv_nsec};
  return true;
}

// FILETIME zero denotes "unavailable"; inode change time is never substituted.
inline void stream_creation_time(const NWindows::NFile::NIO::CFileBase &file, FILETIME &time) {
  CFiTime native{};
  if (stream_birth_time(file, native))
    FiTime_To_FILETIME(native, time);
  else
    time = {0, 0};
}

// Leaves the property empty when the birth time is unavailable.
inline void stream_creation_time(const NWindows::NFile::NIO::CFileBase &file,
                                 NWindows::NCOM::CPropVariant &prop) {
  CFiTime native{};
  if (stream_birth_time(file, native))
    PropVariant_SetFrom_FiTime(prop, native);
}

} // namespace zpf
