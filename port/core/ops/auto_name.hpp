// Upstream's AutoRenamePath: the first free name_N for name, found by binary
// search over 1..2^30, so a long run of taken names costs a few lookups.
// taken(candidate) says whether a name is in use. Returns an empty string when
// that name is taken too.
#pragma once
#include <cstdint>
#include <filesystem>
#include <string>

namespace zpf {
template <class Taken> std::string auto_name(const std::string &name, Taken taken) {
  const std::filesystem::path p(name);
  const auto stem = p.stem().string() + "_", extension = p.extension().string();
  const auto candidate = [&](uint32_t n) {
    return stem + std::to_string(n) + extension;
  };
  uint32_t left = 1, right = uint32_t(1) << 30;
  while (left != right) {
    const uint32_t mid = left + (right - left) / 2;
    if (taken(candidate(mid)))
      left = mid + 1;
    else
      right = mid;
  }
  return taken(candidate(right)) ? std::string() : candidate(right);
}
} // namespace zpf
