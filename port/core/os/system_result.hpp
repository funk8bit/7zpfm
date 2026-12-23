// Results for failed system calls and std::filesystem operations. A permission
// failure or a system limit (descriptors, memory) is reported as such,
// whatever the operation; any other failure keeps the code the caller would
// otherwise report. Read errno straight after the call.
#pragma once
#include "../../abi/zpfm.h"
#include <cerrno>
#include <new>
#include <stdexcept>
#include <system_error>
namespace zpf {
inline bool permission_error(int error) {
  return error == EACCES || error == EPERM;
}
// What the system ran out of, whichever way the operation went: descriptors
// or memory. Zero for any other error.
inline int64_t limit_result(int error) {
  if (error == EMFILE || error == ENFILE)
    return ZPFM_ERR_TOO_MANY_FILES;
  return error == ENOMEM ? ZPFM_ERR_NO_MEM : 0;
}
inline int64_t system_result(int64_t otherwise, int error = errno) {
  if (permission_error(error))
    return ZPFM_ERR_ACCESS;
  const auto limit = limit_result(error);
  return limit ? limit : otherwise;
}
inline int64_t system_result(const std::error_code &code, int64_t otherwise) {
  return code.category() == std::generic_category() || code.category() == std::system_category()
             ? system_result(otherwise, code.value())
             : otherwise;
}
// For port code that answers as the system does, from a catch-all handler
// (exception_barrier.hpp): the errno value of the exception it handles,
// ENOMEM for an allocation failure (a string past its largest size too), a
// system error's own value when it has one, otherwise EIO.
inline int errno_exception() noexcept {
  try {
    throw;
  } catch (const std::bad_alloc &) {
    return ENOMEM;
  } catch (const std::length_error &) {
    return ENOMEM;
  } catch (const std::system_error &e) {
    const auto &category = e.code().category();
    const int value = e.code().value();
    return value != 0 && (category == std::generic_category() || category == std::system_category()) ? value
                                                                                                     : EIO;
  } catch (...) {
    return EIO;
  }
}
// A destination that could not be written: no permission, no space, a file too
// large for its filesystem, a name already in the way, a path too long, a
// system limit, the device's input/output error (as upstream gives the
// system's reason), or another write error.
inline int64_t write_result(int error = errno) {
  return permission_error(error)              ? ZPFM_ERR_ACCESS
         : error == ENOSPC || error == EDQUOT ? ZPFM_ERR_NO_SPACE
         : error == EFBIG                     ? ZPFM_ERR_TOO_LARGE
         : error == EEXIST                    ? ZPFM_ERR_EXISTS
         : error == ENAMETOOLONG              ? ZPFM_ERR_NAME_TOO_LONG
         : error == EIO                       ? ZPFM_ERR_IO
         : limit_result(error)                ? limit_result(error)
                                              : ZPFM_ERR_WRITE;
}
inline int64_t write_result(const std::error_code &code) {
  return code.category() == std::generic_category() || code.category() == std::system_category()
             ? write_result(code.value())
             : ZPFM_ERR_WRITE;
}
// An input that could not be read: no permission, gone, a path too long, a
// link loop, a system limit, the device's input/output error (as upstream
// gives the system's reason), an item no read opens (a FIFO or device, not
// supported: native_io.hpp), or another read error.
inline int64_t read_result(int error = errno) {
  return permission_error(error)                   ? ZPFM_ERR_ACCESS
         : error == ENOENT                         ? ZPFM_ERR_NOT_FOUND
         : error == ENAMETOOLONG                   ? ZPFM_ERR_NAME_TOO_LONG
         : error == ELOOP                          ? ZPFM_ERR_LINK_LOOP
         : error == EIO                            ? ZPFM_ERR_IO
         : error == ENOTSUP || error == EOPNOTSUPP ? ZPFM_ERR_NOT_SUPPORTED
         : limit_result(error)                     ? limit_result(error)
                                                   : ZPFM_ERR_READ;
}
} // namespace zpf
