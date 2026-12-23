// The process's end when a small allocation that has to work fails outside an
// operation (a frontend's window, menus, settings): a fixed, untranslated line
// on stderr written with write(2), then _Exit, with no dialog and nothing else
// allocated, so nothing carries on with wrong data. The core, the Linux layer
// and both Linux frontends end here; Swift's Zpfm.swift (outOfMemoryExit)
// writes the same bytes and ends with the same status. An allocation sized by
// data, or one inside an operation, is not for this: that request or that
// operation fails, said as out of memory, and 7zpfm goes on.
#pragma once
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <new>
#include <unistd.h>

namespace zpf {
// The fatal exit's status, as upstream's file manager ends after an exception
// nothing caught (FM.cpp's WinMain catch).
inline constexpr int out_of_memory_status = 1;

[[noreturn]] inline void out_of_memory_exit() noexcept {
  static constexpr char message[] = "7zpfm: out of memory\n";
  const char *at = message;
  size_t left = sizeof message - 1;
  // A short write goes on from where it stopped; a signal retries; any other
  // failure leaves the line unwritten, and the end is the same.
  while (left > 0) {
    const ssize_t written = ::write(STDERR_FILENO, at, left);
    if (written > 0) {
      at += written;
      left -= size_t(written);
    } else if (written < 0 && errno == EINTR) {
      continue;
    } else {
      break;
    }
  }
  std::_Exit(out_of_memory_status);
}

// The terminate seam, set once at a frontend's start (Swift's through
// zpfm_out_of_memory_exit_at_terminate, zpfm.h): std::terminate entered
// by a std::bad_alloc that leaves a destructor or another noexcept function
// (the C++ runtime then handles that exception: std::current_exception)
// ends at out_of_memory_exit instead of the runtime's message, which
// allocates, and SIGABRT. Every other ending goes to the handler it replaced.
// A joinable std::thread destroyed while an exception unwinds past it calls
// std::terminate with nothing handled, so code that a worker outlives keeps
// its throws inside a noexcept function.
inline void out_of_memory_exit_at_terminate() noexcept {
  static const std::terminate_handler replaced = std::set_terminate([] {
    if (const std::exception_ptr pending = std::current_exception()) {
      try {
        std::rethrow_exception(pending);
      } catch (const std::bad_alloc &) {
        out_of_memory_exit();
      } catch (...) {
      }
    }
    if (replaced)
      replaced();
    std::abort();
  });
  (void)replaced;
}
} // namespace zpf
