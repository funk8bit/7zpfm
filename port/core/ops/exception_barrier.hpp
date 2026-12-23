// Exception barriers. No exception may leave a C entry point, or a port method
// that upstream calls: those are throw() (Z7_COM7F_E), so an exception leaving
// one ends the process whatever its caller catches. A C entry point that can
// throw puts its body in the entry family below (zpf::entry, entry_or,
// entry_void; text.hpp's text_entry). A port method that can throw is a
// function-try-block whose handler returns com_exception. Every catch-all
// classifies here, keeps the exception or rethrows it (the project's tests check it).
// Call the classifiers only from a handler: they rethrow the exception it
// handles.
#pragma once
#include "../../../vendor/7zip/CPP/Common/MyWindows.h"
#include "../../abi/zpfm.h"
#include "../os/system_result.hpp"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <new>
#include <utility>

// Upstream defines no E_UNEXPECTED on POSIX; zpf_map_hresult maps it to an
// internal error.
#ifndef E_UNEXPECTED
#define E_UNEXPECTED ((HRESULT)0x8000FFFFL)
#endif

namespace zpf {
// For a C entry point: a port result as thrown; out of memory for an
// allocation failure (upstream's CPropVariant throws its "out of memory" as a
// string); a filesystem error's reason; otherwise an internal error.
inline int64_t abi_exception() noexcept {
  try {
    throw;
  } catch (int64_t r) {
    return r;
  } catch (const std::bad_alloc &) {
    return ZPFM_ERR_NO_MEM;
  } catch (const char *) {
    return ZPFM_ERR_NO_MEM;
  } catch (const std::filesystem::filesystem_error &e) {
    return e.code() == std::errc::not_enough_memory ? ZPFM_ERR_NO_MEM
                                                    : system_result(e.code(), ZPFM_ERR_INTERNAL);
  } catch (...) {
    return ZPFM_ERR_INTERNAL;
  }
}
// For a C entry point that returns nothing, so cannot report a failure, and
// whose only exception is a lock or a thread join refused for a broken object
// (a programming error): from its handler, says which entry point and why, and
// ends the process.
[[noreturn]] inline void abi_stop(const char *entry) noexcept {
  const char *why = "an unknown exception";
  try {
    throw;
  } catch (const std::exception &e) {
    why = e.what();
  } catch (...) {
  }
  std::fprintf(stderr, "7zpfm: %s: %s\n", entry, why);
  std::abort();
}
// The barrier of a C entry point that returns a result: body's result, or the
// exception it throws as abi_exception classes it.
template <class Body> int64_t entry(Body &&body) noexcept {
  try {
    return body();
  } catch (...) {
    return abi_exception();
  }
}
// The barrier of a C entry point whose contract has one failure value (a
// presentation helper's -1 or -2): body's value, or failure for any exception.
template <class R, class Body> R entry_or(R failure, Body &&body) noexcept {
  try {
    return body();
  } catch (...) {
    return failure;
  }
}
// The barrier of a C entry point that returns nothing, whose only exception is
// a programming error (abi_stop): body, or the process ends saying why.
template <class Body> void entry_void(const char *name, Body &&body) noexcept {
  try {
    body();
  } catch (...) {
    abi_stop(name);
  }
}
// Whether an exception is being handled and it is a failure to allocate, as
// abi_exception classes it. Callable anywhere: false when none is handled.
inline bool handling_out_of_memory() noexcept {
  const auto current = std::current_exception();
  if (!current)
    return false;
  try {
    std::rethrow_exception(current);
  } catch (...) {
    return abi_exception() == ZPFM_ERR_NO_MEM;
  }
}
// For a port COM method: E_OUTOFMEMORY for an allocation failure, as upstream's
// COM_TRY_END returns; E_ABORT for a cancellation; otherwise E_UNEXPECTED (an
// internal error). Where the operation keeps the exception to report its own
// reason (State::caught), upstream only needs to stop.
inline HRESULT com_exception() noexcept {
  try {
    throw;
  } catch (int64_t r) {
    return r == ZPFM_ERR_ABORTED ? E_ABORT : r == ZPFM_ERR_NO_MEM ? E_OUTOFMEMORY : E_UNEXPECTED;
  } catch (const std::bad_alloc &) {
    return E_OUTOFMEMORY;
  } catch (const char *) {
    return E_OUTOFMEMORY;
  } catch (...) {
    return E_UNEXPECTED;
  }
}
// IFolderCompare::CompareItems is throw() and answers an order, not a result.
// One that fails keeps its exception here and answers 0 (compare_failed); the
// sort that called it rethrows it at once (compare_rethrow) rather than go on
// with an order that is not consistent.
inline std::exception_ptr &compare_failure() noexcept {
  thread_local std::exception_ptr failure;
  return failure;
}
inline int compare_failed() noexcept {
  compare_failure() = std::current_exception();
  return 0;
}
inline void compare_rethrow() {
  if (compare_failure())
    std::rethrow_exception(std::exchange(compare_failure(), nullptr));
}
} // namespace zpf
