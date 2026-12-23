// Volume size grammar for archive volumes and Split, shared by operation and
// presentation.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace zpf {
// Upstream's CApp::Split (FileManager/PanelSplitFile.cpp) refuses this many
// volumes or more, after its question for 100 or more: "too big number of
// parts".
constexpr uint64_t kTooManyVolumes = uint64_t(1) << 29;
// Upstream's ParseVolumeSizes (FileManager/SplitUtils.cpp): sizes separated by
// spaces; each may be followed by a unit B, K, M, G or T, and what follows the
// unit up to the next space is ignored ("650M - CD"); '-' ends the text, so
// "-" alone asks for no volumes (an empty result). A zero size, a number too
// large, or anything else is refused.
inline bool volumeSizes(const char *text, std::vector<uint64_t> &sizes) {
  sizes.clear();
  if (!text)
    return false;
  const std::string s(text);
  bool prevIsNumber = false;
  for (size_t i = 0; i < s.size();) {
    char c = s[i++];
    if (c == ' ')
      continue;
    if (c == '-')
      return true;
    if (prevIsNumber) {
      prevIsNumber = false;
      unsigned bits = 0;
      switch (c | 32) {
      case 'b':
        continue;
      case 'k':
        bits = 10;
        break;
      case 'm':
        bits = 20;
        break;
      case 'g':
        bits = 30;
        break;
      case 't':
        bits = 40;
        break;
      }
      if (bits) {
        if (sizes.back() >= (uint64_t(1) << (64 - bits)))
          return false;
        sizes.back() <<= bits;
        while (i < s.size() && s[i] != ' ')
          ++i;
        continue;
      }
    }
    --i;
    // ConvertStringToUInt64: digits, failing on overflow.
    uint64_t n = 0;
    const size_t start = i;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
      const unsigned d = unsigned(s[i] - '0');
      if (n > (UINT64_MAX - d) / 10)
        return false;
      n = n * 10 + d;
      ++i;
    }
    if (i == start || n == 0)
      return false;
    sizes.push_back(n);
    prevIsNumber = true;
  }
  return true;
}
} // namespace zpf
