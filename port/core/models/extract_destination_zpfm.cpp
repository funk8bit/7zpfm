// The Extract destination (port/abi/extract/zpfm_extract.h): the folder the dialog
// proposes, the folder its fields name, and whether Extract to "name/" removes
// a duplicated root folder. The dialog's model (extract_zpfm.cpp) stays free of
// the engine; these use it.
#include "../os/os_edge.hpp"
#include "../../abi/extract/zpfm_extract.h"
#include "../../abi/navigation/zpfm_navigation.h"
#include "../../abi/transfer/zpfm_transfer_target.h"
#include "text.hpp"
#include <string>
#include <sys/stat.h>

namespace {
// path made absolute against base, "." and ".." resolved by name.
std::string absolute(const char *base, const std::string &path) {
  if (path.empty())
    return absolute("/", base);
  std::string out(256, '\0');
  auto n = zpf_navigation_absolute(base, path.c_str(), out.data(), static_cast<int64_t>(out.size()));
  if (n > static_cast<int64_t>(out.size())) {
    out.resize(static_cast<size_t>(n));
    n = zpf_navigation_absolute(base, path.c_str(), out.data(), n);
  }
  if (n <= 0)
    throw n == ZPFM_ERR_NO_MEM ? ZPFM_ERR_NO_MEM : ZPFM_ERR_INVALID_ARG;
  out.resize(static_cast<size_t>(n - 1));
  return out;
}
} // namespace

extern "C" int64_t zpf_extract_proposal(const char *panel, int64_t view, const char *other, char *out,
                                        int64_t capacity) {
  if (!panel || panel[0] != '/' || (view != 0 && view != 1) || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    struct stat st{};
    if (!view)
      return zpf::copyText(absolute("/", panel), out, capacity);
    if (other && other[0] == '/' && !zpf::os::stat(other, &st) && S_ISDIR(st.st_mode))
      return zpf::copyText(absolute("/", other), out, capacity);
    // The view's folder reduced to the folder on disk that holds the archive.
    std::string reduced(256, '\0');
    auto n = zpf_transfer_target_offer(panel, reduced.data(), static_cast<int64_t>(reduced.size()));
    if (n > static_cast<int64_t>(reduced.size())) {
      reduced.resize(static_cast<size_t>(n));
      n = zpf_transfer_target_offer(panel, reduced.data(), n);
    }
    if (n <= 0)
      return n == ZPFM_ERR_NO_MEM ? ZPFM_ERR_NO_MEM : ZPFM_ERR_INVALID_ARG;
    reduced.resize(static_cast<size_t>(n - 1));
    return zpf::copyText(absolute("/", reduced), out, capacity);
  });
}

extern "C" int64_t zpf_extract_destination(const char *base, const char *directory, const char *name,
                                           char *out, int64_t capacity) {
  if (!base || base[0] != '/' || !directory || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::string path = zpf::trimmed(directory);
    const std::string leaf = name ? zpf::trimmed(name) : std::string();
    if (!leaf.empty())
      path = path.empty() ? leaf : path + "/" + leaf;
    return zpf::copyText(absolute(base, path), out, capacity);
  });
}

extern "C" int64_t zpf_extract_to_eliminates(void) {
  ZpfmSetting setting{};
  const int64_t r = zpfm_settings_get("Options/ElimDupExtract", ZPFM_SETTING_BOOL, &setting, nullptr, 0);
  if (r == ZPFM_ERR_NO_MEM)
    return r;
  return r == ZPFM_OK && !setting.number ? 0 : 1;
}
