#include "io_buffer.hpp"
#include <array>
#include <mutex>
#include <utility>

namespace zpf {
namespace {
// One pool per engine image, initialized on first use and destroyed at shutdown.
// Eight idle buffers retain at most 512 KiB. Active demand is unlimited: excess
// buffers are freed on return, never by waiting for another operation's lease.
// Fixed bookkeeping makes return allocation-free. Only checkout/return/stats
// hold the mutex; callers perform all I/O, traversal and callbacks unlocked.
struct Pool {
  std::mutex mutex;
  std::array<std::unique_ptr<char[]>, ioBufferIdleLimit> idle;
  std::size_t count = 0, active = 0, allocations = 0;
};
Pool &pool() {
  static Pool value;
  return value;
}
} // namespace
IoBuffer::IoBuffer() {
  auto &p = pool();
  std::lock_guard<std::mutex> lock(p.mutex);
  if (p.count)
    storage_ = std::move(p.idle[--p.count]);
  else {
    storage_.reset(new char[size()]);
    ++p.allocations;
  }
  ++p.active;
}
void IoBuffer::release() noexcept {
  if (!storage_)
    return;
  auto &p = pool();
  {
    std::lock_guard<std::mutex> lock(p.mutex);
    --p.active;
    if (p.count < ioBufferIdleLimit)
      p.idle[p.count++] = std::move(storage_);
  }
  storage_.reset(); // Free excess demand outside the lock.
}
IoBuffer::~IoBuffer() {
  release();
}
IoBuffer::IoBuffer(IoBuffer &&other) noexcept : storage_(std::move(other.storage_)) {
}
IoBuffer &IoBuffer::operator=(IoBuffer &&other) noexcept {
  if (this != &other) {
    release();
    storage_ = std::move(other.storage_);
  }
  return *this;
}
IoBufferStats ioBufferStats() {
  auto &p = pool();
  std::lock_guard<std::mutex> lock(p.mutex);
  return {p.allocations, p.active, p.count};
}
} // namespace zpf
