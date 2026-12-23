#include "../../abi/extract/zpfm_extract.h"
#include "text.hpp"
#include <string>
#include <new>
struct zpf_extract {
  int64_t options[ZPF_E_OPTION_COUNT] = {0, 0, 1, 0, 0, 0};
  std::string text[ZPF_E_TEXT_COUNT];
};
// The path modes offered, upstream's (ExtractDialog.cpp, kPathMode_IDs).
static const char *paths[] = {"Full pathnames", "No pathnames", "Absolute pathnames"};
static const char *overwrites[] = {"Ask before overwrite", "Overwrite without prompt", "Skip existing files",
                                   "Auto rename", "Auto rename existing files"};
namespace {
// Upstream's remembered values (ZipRegistry.cpp, NExtract).
const char *const kExtractMode = "Extraction/ExtractMode";
const char *const kOverwriteMode = "Extraction/OverwriteMode";
const char *const kSplitDest = "Extraction/SplitDest";
const char *const kElimDup = "Extraction/ElimDup";
const char *const kShowPassword = "Extraction/ShowPassword";
// One value of the store; false when it is absent or cannot be read. Running
// out of memory is noted in failure.
bool stored(ZpfExtractSettingsGet get, const char *key, int64_t type, int64_t &value, int64_t &failure) {
  ZpfmSetting setting{};
  const int64_t r = get(key, type, &setting, nullptr, 0);
  if (r == ZPFM_ERR_NO_MEM)
    failure = r;
  if (r != ZPFM_OK)
    return false;
  value = setting.number;
  return true;
}
} // namespace
extern "C" {
int zpf_extract_open(int64_t version, const char *directory, const char *name, zpf_extract **out) {
  if (version != 1 || !directory || !name || !out)
    return -1;
  return int(zpf::entry([&]() -> int64_t {
    auto *m = new zpf_extract;
    try {
      m->text[0] = directory;
      m->text[1] = name;
    } catch (...) {
      delete m;
      throw;
    }
    *out = m;
    return 0;
  }));
}
void zpf_extract_close(zpf_extract *m) {
  delete m;
}
int zpf_extract_info_get(const zpf_extract *m, zpf_extract_info *out) {
  if (!m || !out)
    return -1;
  *out = {1, 0};
  return 0;
}
const char *zpf_extract_choice(int option, int64_t i) {
  if (i < 0)
    return nullptr;
  if (option == ZPF_E_PATH_MODE && i < 3)
    return paths[i];
  if (option == ZPF_E_OVERWRITE_MODE && i < 5)
    return overwrites[i];
  return nullptr;
}
int zpf_extract_get(const zpf_extract *m, int option, int64_t *out) {
  if (!m || !out || option < 0 || option >= ZPF_E_OPTION_COUNT)
    return -1;
  *out = m->options[option];
  return 0;
}
int zpf_extract_set(zpf_extract *m, int option, int64_t value) {
  if (!m || option < 0 || option >= ZPF_E_OPTION_COUNT || value < 0)
    return -1;
  const int max = option == ZPF_E_PATH_MODE        ? 2
                  : option == ZPF_E_OVERWRITE_MODE ? 4
                  : option == ZPF_E_SECURITY       ? 0
                                                   : 1;
  if (value > max)
    return -1;
  m->options[option] = value;
  return 0;
}
const char *zpf_extract_text(const zpf_extract *m, int field) {
  return m && field >= 0 && field < ZPF_E_TEXT_COUNT ? m->text[field].c_str() : nullptr;
}
int zpf_extract_set_text(zpf_extract *m, int field, const char *value) {
  if (!m || field < 0 || field >= ZPF_E_TEXT_COUNT || !value)
    return -1;
  return int(zpf::entry([&]() -> int64_t {
    std::string s(value);
    m->text[field].swap(s);
    return 0;
  }));
}
int64_t zpf_extract_load(zpf_extract *m, ZpfExtractSettingsGet get) {
  if (!m || !get)
    return ZPFM_ERR_INVALID_ARG;
  int64_t v = 0, failure = ZPFM_OK;
  // Upstream's path modes: 0 full, 1 current paths (read as full by its
  // dialog), 2 no paths. Absolute paths (3) are not remembered: a dialog never
  // opens with them chosen.
  if (stored(get, kExtractMode, ZPFM_SETTING_U32, v, failure) && v >= 0 && v <= 2)
    m->options[ZPF_E_PATH_MODE] = v == 2 ? 1 : 0;
  if (stored(get, kOverwriteMode, ZPFM_SETTING_U32, v, failure) && v >= 0 && v <= 4)
    m->options[ZPF_E_OVERWRITE_MODE] = v;
  if (stored(get, kSplitDest, ZPFM_SETTING_BOOL, v, failure))
    m->options[ZPF_E_SPLIT] = v != 0;
  if (stored(get, kElimDup, ZPFM_SETTING_BOOL, v, failure))
    m->options[ZPF_E_ELIM_DUP] = v != 0;
  if (stored(get, kShowPassword, ZPFM_SETTING_BOOL, v, failure))
    m->options[ZPF_E_SHOW_PASSWORD] = v != 0;
  return failure;
}
int64_t zpf_extract_save(const zpf_extract *m, ZpfExtractSettingsSet set) {
  if (!m || !set)
    return ZPFM_ERR_INVALID_ARG;
  const int64_t mode = m->options[ZPF_E_PATH_MODE];
  const struct {
    const char *key;
    int64_t type, value;
  } values[] = {{kExtractMode, ZPFM_SETTING_U32, mode == 1 ? 2 : 0},
                {kOverwriteMode, ZPFM_SETTING_U32, m->options[ZPF_E_OVERWRITE_MODE]},
                {kSplitDest, ZPFM_SETTING_BOOL, m->options[ZPF_E_SPLIT]},
                {kElimDup, ZPFM_SETTING_BOOL, m->options[ZPF_E_ELIM_DUP]},
                {kShowPassword, ZPFM_SETTING_BOOL, m->options[ZPF_E_SHOW_PASSWORD]}};
  for (const auto &value : values) {
    ZpfmSetting setting{};
    setting.number = value.value;
    if (const int64_t r = set(value.key, value.type, &setting))
      return r;
  }
  return ZPFM_OK;
}
int64_t zpf_extract_open_text(const char *folder, const char *name, int64_t split, char *out,
                              int64_t capacity) {
  if (!folder || !name || (split != 0 && split != 1) || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::string text(folder);
    // No trailing '/', except the root's (zpfm_extract.h).
    while (text.size() > 1 && text.back() == '/')
      text.pop_back();
    if (!split && *name) {
      // Upstream's whole DirPath: the folder, then the archive's subfolder.
      if (text.empty() || text.back() != '/')
        text += '/';
      text += name;
    }
    return zpf::copyText(text, out, capacity);
  });
}
}
