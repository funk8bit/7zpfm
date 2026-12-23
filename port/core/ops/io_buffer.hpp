// Internal scratch storage only; never part of the flat C ABI.
#pragma once
#include <cstddef>
#include <memory>

namespace zpf {
class IoBuffer {
public:
  static constexpr std::size_t size() noexcept { return 64 * 1024; }
  IoBuffer();
  ~IoBuffer();
  IoBuffer(IoBuffer &&) noexcept;
  IoBuffer &operator=(IoBuffer &&) noexcept;
  IoBuffer(const IoBuffer &) = delete;
  IoBuffer &operator=(const IoBuffer &) = delete;
  char *data() const noexcept { return storage_.get(); }

private:
  void release() noexcept;
  std::unique_ptr<char[]> storage_;
};
// Internal deterministic diagnostics, not exported by the engine ABI.
struct IoBufferStats {
  std::size_t allocations, active, idle;
};
IoBufferStats ioBufferStats();
inline constexpr std::size_t ioBufferIdleLimit = 8;
} // namespace zpf
