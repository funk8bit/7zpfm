// Options and the panels' preferences (options/zpfm_options.h): one table of
// keys and defaults for both frontends' Options pages and panels, the commit
// of a page's changes and the words of a failure.
#include "../../abi/options/zpfm_options.h"
#include "../../abi/archive/zpfm_memory.h"
#include "compress_caps.hpp"
#include "name_rules.hpp"
#include "text.hpp"
#include "zpfm_kv.hpp"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <vector>

namespace {
// Upstream's CFmSettings::Load defaults (RegistryUtils.cpp): every display
// option off, the time level at minutes (Panel.h, kTimestampPrintLevel_MIN).
// Show real file icons stays on (DIVERGENCES.md). 7zpfm's own keys follow.
const ZpfOption kOptions[] = {
    {"FM/ShowDots", ZPFM_SETTING_BOOL, 0},
    {"FM/ShowRealFileIcons", ZPFM_SETTING_BOOL, 1},
    {"FM/FullRow", ZPFM_SETTING_BOOL, 0},
    {"FM/ShowGrid", ZPFM_SETTING_BOOL, 0},
    {"FM/SingleClick", ZPFM_SETTING_BOOL, 0},
    {"FM/AlternativeSelection", ZPFM_SETTING_BOOL, 0},
    {"FM/TimePrecision", ZPFM_SETTING_U32, 1},
    {"FM/TimeUTC", ZPFM_SETTING_BOOL, 0},
    {"LargePages", ZPFM_SETTING_BOOL, 0},
    {"Extraction/MemLimit", ZPFM_SETTING_U32, 0},
    {"Options/WorkDirType", ZPFM_SETTING_U32, 0},
    {"Options/WorkDirPath", ZPFM_SETTING_STRING, 0},
    {"Options/TempRemovableOnly", ZPFM_SETTING_BOOL, 1},
    {"Options/UseTrash", ZPFM_SETTING_BOOL, 1},
    // The 7-Zip page (ZipRegistry.cpp CContextMenuInfo::Load).
    {"Options/CascadedMenu", ZPFM_SETTING_BOOL, 1},
    {"Options/MenuIcons", ZPFM_SETTING_BOOL, 0},
    {"Options/ElimDupExtract", ZPFM_SETTING_BOOL, 1},
    {"Options/ContextMenu", ZPFM_SETTING_U32, 0xFFFFFFFF},
    {"FM/ArchiveDragCompatibility", ZPFM_SETTING_BOOL, 0},
    {"FM/Viewer", ZPFM_SETTING_STRING, 0},
    {"FM/Editor", ZPFM_SETTING_STRING, 0},
    {"FM/Diff", ZPFM_SETTING_STRING, 0},
    {"Lang", ZPFM_SETTING_STRING, 0},
};

// A template's %1 and %2 filled in one pass, so that neither value is read
// as a placeholder.
std::string fill(const std::string &words, const std::string &first, const std::string &second) {
  std::string text;
  for (size_t i = 0; i < words.size(); ++i)
    if (words[i] == '%' && i + 1 < words.size() && (words[i + 1] == '1' || words[i + 1] == '2'))
      text += words[++i] == '1' ? first : second;
    else
      text += words[i];
  return text;
}
} // namespace

extern "C" int64_t zpf_options_abi_version(void) {
  return ZPF_OPTIONS_ABI_VERSION;
}

extern "C" const ZpfOption *zpf_option(const char *key) {
  if (!key)
    return nullptr;
  for (const auto &option : kOptions)
    if (std::strcmp(option.key, key) == 0)
      return &option;
  return nullptr;
}

extern "C" int64_t zpf_option_number(const char *key, int64_t read, int64_t number, int64_t no_path,
                                     int64_t *out) {
  const ZpfOption *option = zpf_option(key);
  if (!option || option->type == ZPFM_SETTING_STRING || !out)
    return ZPFM_ERR_INVALID_ARG;
  int64_t value = read == ZPFM_OK ? number : option->fallback;
  // Upstream's load rules (ZipRegistry.cpp, SettingsPage.cpp, Panel.h).
  if (std::strcmp(key, "Options/WorkDirType") == 0 && (value < 0 || value > 2 || (value == 2 && no_path)))
    value = 0;
  if (std::strcmp(key, "Extraction/MemLimit") == 0 && (value == 0 || value == int64_t(UINT32_MAX)))
    value = 0;
  if (std::strcmp(key, "FM/TimePrecision") == 0)
    value = std::clamp<int64_t>(value, 0, 4);
  *out = value;
  return read == ZPFM_OK || read == ZPFM_ERR_NOT_FOUND ? ZPFM_OK : read;
}

namespace {
// The Time menu's choices taken in this process (zpf_time_format_choose),
// FM/TimePrecision's and FM/TimeUTC's, or -1.
std::atomic<int64_t> g_time_choice[2] = {-1, -1};
} // namespace

extern "C" int64_t zpf_time_format_choose(ZpfExtractSettingsSet set, const char *key, int64_t value) {
  const int slot = !key ? -1 : !strcmp(key, "FM/TimePrecision") ? 0 : !strcmp(key, "FM/TimeUTC") ? 1 : -1;
  if (!set || slot < 0 || value < 0 || value > (slot == 0 ? 4 : 1))
    return ZPFM_ERR_INVALID_ARG;
  g_time_choice[slot] = value;
  ZpfmSetting setting{};
  setting.number = value;
  return set(key, slot == 0 ? ZPFM_SETTING_U32 : ZPFM_SETTING_BOOL, &setting);
}

extern "C" int64_t zpf_panel_options(ZpfExtractSettingsGet get, ZpfPanelOptions *out,
                                     const char **failed_key) {
  if (!out || !failed_key)
    return ZPFM_ERR_INVALID_ARG;
  static const char *const keys[] = {
      "FM/ShowDots",    "FM/ShowRealFileIcons",    "FM/FullRow",       "FM/ShowGrid",
      "FM/SingleClick", "FM/AlternativeSelection", "FM/TimePrecision", "FM/TimeUTC"};
  int64_t *const fields[] = {&out->show_dots,    &out->real_icons,  &out->full_row,       &out->show_grid,
                             &out->single_click, &out->alternative, &out->time_precision, &out->time_utc};
  int64_t result = ZPFM_OK;
  *failed_key = nullptr;
  for (size_t i = 0; i < sizeof keys / sizeof *keys; ++i) {
    const ZpfOption *option = zpf_option(keys[i]);
    ZpfmSetting value{};
    const int64_t read = get ? get(keys[i], option->type, &value, nullptr, 0) : ZPFM_ERR_NOT_FOUND;
    int64_t number = 0;
    const int64_t r = zpf_option_number(keys[i], read, value.number, 0, &number);
    *fields[i] = option->type == ZPFM_SETTING_BOOL ? number != 0 : number;
    if (r != ZPFM_OK && result == ZPFM_OK) {
      result = r;
      *failed_key = keys[i];
    }
  }
  // The Time menu's choice applies whether or not it was saved.
  for (int slot = 0; get && slot < 2; ++slot)
    if (const int64_t chosen = g_time_choice[slot]; chosen >= 0)
      *(slot == 0 ? &out->time_precision : &out->time_utc) = chosen;
  return result;
}

extern "C" int64_t zpf_context_menu_options(ZpfExtractSettingsGet get, ZpfContextMenuOptions *out,
                                            const char **failed_key) {
  if (!out || !failed_key)
    return ZPFM_ERR_INVALID_ARG;
  static const char *const keys[] = {"Options/CascadedMenu", "Options/MenuIcons", "Options/ElimDupExtract",
                                     "Options/ContextMenu"};
  int64_t *const fields[] = {&out->cascaded, &out->icons, &out->elim_dup, &out->flags};
  int64_t result = ZPFM_OK;
  *failed_key = nullptr;
  for (size_t i = 0; i < sizeof keys / sizeof *keys; ++i) {
    const ZpfOption *option = zpf_option(keys[i]);
    ZpfmSetting value{};
    const int64_t read = get ? get(keys[i], option->type, &value, nullptr, 0) : ZPFM_ERR_NOT_FOUND;
    int64_t number = 0;
    const int64_t r = zpf_option_number(keys[i], read, value.number, 0, &number);
    *fields[i] = option->type == ZPFM_SETTING_BOOL ? number != 0 : number & 0xFFFFFFFF;
    if (r != ZPFM_OK && result == ZPFM_OK) {
      result = r;
      *failed_key = keys[i];
    }
  }
  return result;
}

extern "C" int64_t zpf_work_dir_options(ZpfExtractSettingsGet get, ZpfWorkDirOptions *out,
                                        const char **failed_key) {
  if (!out || !failed_key)
    return ZPFM_ERR_INVALID_ARG;
  *out = {0, 1, 0};
  *failed_key = nullptr;
  if (!get)
    return ZPFM_OK;
  const auto failed = [&](const char *key, int64_t read) {
    *out = {0, 1, 0};
    *failed_key = key;
    return read;
  };
  ZpfmSetting value{};
  int64_t read = get("Options/WorkDirType", ZPFM_SETTING_U32, &value, nullptr, 0);
  if (read == ZPFM_ERR_NOT_FOUND)
    return ZPFM_OK;
  if (read != ZPFM_OK)
    return failed("Options/WorkDirType", read);
  const int64_t type = value.number;
  // A text that does not fit an empty buffer gives the size it needs: the
  // path is saved, empty or not.
  ZpfmSetting path{};
  read = get("Options/WorkDirPath", ZPFM_SETTING_STRING, &path, nullptr, 0);
  if (read != ZPFM_OK && read != ZPFM_ERR_NOT_FOUND && read <= 0)
    return failed("Options/WorkDirPath", read);
  out->path_saved = read != ZPFM_ERR_NOT_FOUND;
  zpf_option_number("Options/WorkDirType", ZPFM_OK, type, !out->path_saved, &out->mode);
  read = get("Options/TempRemovableOnly", ZPFM_SETTING_BOOL, &value, nullptr, 0);
  if (read == ZPFM_OK)
    out->removable_only = value.number != 0;
  else if (read != ZPFM_ERR_NOT_FOUND)
    return failed("Options/TempRemovableOnly", read);
  return ZPFM_OK;
}

extern "C" int64_t zpf_association_toggle(ZpfAssociationCell *cells, int64_t count, const int64_t *rows,
                                          int64_t n, int64_t can_clear) {
  if (count < 0 || n < 0 || (count && !cells) || (n && !rows))
    return ZPFM_ERR_INVALID_ARG;
  for (int64_t i = 0; i < n; ++i)
    if (rows[i] < 0 || rows[i] >= count)
      return ZPFM_ERR_INVALID_ARG;
  if (!n)
    return ZPFM_OK;
  bool clearRows = false;
  int64_t counters[3] = {};
  for (int64_t i = 0; i < n; ++i) {
    const ZpfAssociationCell &cell = cells[rows[i]];
    int64_t next = ZPF_ASSOCIATION_SEVENZIP;
    if (cell.state == ZPF_ASSOCIATION_SEVENZIP)
      next = ZPF_ASSOCIATION_CLEAR;
    else if (cell.state == ZPF_ASSOCIATION_CLEAR) {
      clearRows = true;
      if (cell.other)
        next = ZPF_ASSOCIATION_OTHER;
    }
    ++counters[next];
  }
  int64_t state = ZPF_ASSOCIATION_CLEAR;
  if (counters[ZPF_ASSOCIATION_OTHER])
    state = ZPF_ASSOCIATION_OTHER;
  else if (counters[ZPF_ASSOCIATION_SEVENZIP])
    state = ZPF_ASSOCIATION_SEVENZIP;
  for (int64_t i = 0; i < n; ++i) {
    ZpfAssociationCell &cell = cells[rows[i]];
    bool change = state == ZPF_ASSOCIATION_CLEAR   ? true
                  : state == ZPF_ASSOCIATION_OTHER ? cell.other != 0
                                                   : !(cell.other && clearRows);
    int64_t next = state;
    // Where a type cannot be left without a default, it goes back to its
    // program instead, or stays; one that had none may have none again.
    if (next == ZPF_ASSOCIATION_CLEAR && !can_clear && cell.initial != ZPF_ASSOCIATION_CLEAR) {
      next = ZPF_ASSOCIATION_OTHER;
      change = cell.other != 0;
    }
    if (change)
      cell.state = next;
  }
  return ZPFM_OK;
}

namespace {
const ZpfOptionsRow kLayout[] = {
#include "../../specs/options_layout.inc"
};
} // namespace

extern "C" int64_t zpf_options_layout_count(void) {
  return int64_t(sizeof kLayout / sizeof *kLayout);
}

extern "C" int64_t zpf_options_layout_row(int64_t index, ZpfOptionsRow *out) {
  if (!out || index < 0 || index >= zpf_options_layout_count())
    return ZPFM_ERR_INVALID_ARG;
  *out = kLayout[index];
  return ZPFM_OK;
}

extern "C" int64_t zpf_association_choose(ZpfAssociationRow *rows, int64_t count, const int64_t *chosen,
                                          int64_t n, int64_t can_clear) {
  if (count < 0 || n < 0 || (count && !rows) || (n && !chosen))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // The groups of the chosen rows (every row with none chosen), then each
    // row of them, in order.
    std::vector<int64_t> groups, indices;
    for (int64_t i = 0; i < (n ? n : count); ++i) {
      const int64_t row = n ? chosen[i] : i;
      if (row < 0 || row >= count)
        return ZPFM_ERR_INVALID_ARG;
      if (rows[row].group >= 0 && std::find(groups.begin(), groups.end(), rows[row].group) == groups.end())
        groups.push_back(rows[row].group);
    }
    for (int64_t i = 0; i < count; ++i)
      if (std::find(groups.begin(), groups.end(), rows[i].group) != groups.end())
        indices.push_back(i);
    if (indices.empty())
      return ZPFM_ERR_NOT_FOUND;
    std::vector<ZpfAssociationCell> cells;
    for (int64_t i = 0; i < count; ++i)
      cells.push_back(rows[i].cell);
    const int64_t r =
        zpf_association_toggle(cells.data(), count, indices.data(), int64_t(indices.size()), can_clear);
    for (int64_t i = 0; r == ZPFM_OK && i < count; ++i)
      rows[i].cell = cells[size_t(i)];
    return r;
  });
}

extern "C" int64_t zpf_association_apply(ZpfAssociationRow *rows, int64_t count, ZpfAssociationSet set,
                                         void *user) {
  if (count < 0 || (count && !rows) || !set)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // A group shared by several rows is set once, by its first changed row.
    std::vector<int64_t> changes, groups;
    for (int64_t i = 0; i < count; ++i)
      if (rows[i].cell.state != rows[i].was.state && rows[i].group >= 0 &&
          std::find(groups.begin(), groups.end(), rows[i].group) == groups.end()) {
        groups.push_back(rows[i].group);
        changes.push_back(i);
      }
    if (changes.empty())
      return ZPFM_OK;
    std::vector<int64_t> done(changes.size());
    const int64_t r = set(user, changes.data(), int64_t(changes.size()), done.data());
    for (int64_t i = 0; i < count; ++i) {
      if (rows[i].cell.state == rows[i].was.state)
        continue;
      const auto at = std::find(groups.begin(), groups.end(), rows[i].group);
      if (at != groups.end() && done[size_t(at - groups.begin())]) {
        rows[i].cell.initial = rows[i].cell.state;
        rows[i].was = rows[i].cell;
      } else
        rows[i].cell = rows[i].was;
    }
    return r;
  });
}

extern "C" int64_t zpf_settings_commit(const ZpfSettingDraft *items, int64_t count, ZpfSettingSet set,
                                       void *user, int64_t *done, int64_t *failed, int64_t *failure) {
  if ((!items && count) || count < 0 || (!done && count) || !failed || !failure)
    return ZPFM_ERR_INVALID_ARG;
  *failed = -1;
  *failure = ZPF_SETTINGS_FAILED_SAVE;
  return zpf::entry([&]() -> int64_t {
    std::vector<int64_t> order;
    order.reserve(size_t(count));
    for (int64_t i = 0; i < count; ++i) {
      done[i] = 0;
      if (!items[i].key || (items[i].type == ZPFM_SETTING_STRING && items[i].length < 0) ||
          (items[i].type == ZPFM_SETTING_STRING && items[i].length && !items[i].text))
        return ZPFM_ERR_INVALID_ARG;
      order.push_back(i);
    }
    // A text cut at a NUL, or not UTF-8, refuses the draft before any part of
    // it is saved.
    for (const int64_t i : order) {
      if (items[i].type != ZPFM_SETTING_STRING)
        continue;
      const auto *text = reinterpret_cast<const unsigned char *>(items[i].text ? items[i].text : "");
      const size_t length = size_t(items[i].length);
      if (std::memchr(text, 0, length) || !zpf::valid_utf8(text, length)) {
        *failed = i;
        *failure = std::memchr(text, 0, length) ? ZPF_SETTINGS_FAILED_NUL : ZPF_SETTINGS_FAILED_UTF8;
        return ZPFM_ERR_INVALID_ARG;
      }
    }
    std::stable_sort(order.begin(), order.end(),
                     [&](int64_t a, int64_t b) { return std::strcmp(items[a].key, items[b].key) < 0; });
    for (const int64_t i : order) {
      ZpfmSetting value{};
      value.number = items[i].number;
      std::string text;
      if (items[i].type == ZPFM_SETTING_STRING) {
        text.assign(items[i].text ? items[i].text : "", size_t(items[i].length));
        value.text = text.c_str();
      }
      const int64_t r = set ? set(user, items[i].key, items[i].type, &value)
                            : zpfm_settings_set(items[i].key, items[i].type, &value);
      if (r != ZPFM_OK) {
        *failed = i;
        return r;
      }
      done[i] = 1;
    }
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_settings_failure_text(int64_t failure, const char *key, int64_t result,
                                             ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  if (!key || failure < ZPF_SETTINGS_FAILED_READ || failure > ZPF_SETTINGS_FAILED_DISPLAY || capacity < 0 ||
      (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    const std::string reason = t(zpfm_strerror(result));
    std::string text;
    switch (failure) {
    case ZPF_SETTINGS_FAILED_READ:
      text = fill(t(ZPF_TEXT("Cannot read settings: %1 (%2). Editing is disabled.")), key, reason);
      break;
    case ZPF_SETTINGS_FAILED_SAVE:
      text = fill(
          t(ZPF_TEXT("Cannot save settings: %1 (%2). Earlier changes may have been saved. Retry or Cancel.")),
          key, reason);
      break;
    case ZPF_SETTINGS_FAILED_NUL:
      text = t(ZPF_TEXT("Cannot save settings: %1 contains a NUL character."), key);
      break;
    case ZPF_SETTINGS_FAILED_UTF8:
      text = t(ZPF_TEXT("Cannot save settings: %1 contains invalid UTF-8."), key);
      break;
    case ZPF_SETTINGS_FAILED_DISPLAY:
      text = t(ZPF_TEXT("Cannot save display settings (%1)."), reason.c_str());
      break;
    default:
      // The core's settings store that cannot be read at all, or another
      // version's, gives every preference its default, and the startup
      // warning names it (zpf_settings_store_warning_text): a panel says
      // nothing more. Out of memory or descriptors is still said.
      if (NZpfm::NKv::State() >= 0 || result == ZPFM_ERR_NO_MEM || result == ZPFM_ERR_TOO_MANY_FILES)
        text = fill(t(ZPF_TEXT("Cannot read settings: %1 (%2).")), key, reason);
    }
    return zpf::copyText(text, out, capacity);
  });
}

extern "C" int64_t zpf_memory_limit_field(int64_t *most, int64_t *typed, ZpfTextLookup lookup, void *user,
                                          char *out, int64_t capacity) {
  if (!most || !typed || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  // SettingsPage.cpp: the RAM rounded to the nearest GB, at least 1; then the
  // range and the unit of the memory request's own field.
  const int64_t ram = zpf::hardware_ram();
  ZpfMemoryRequest request{};
  request.struct_size = sizeof request;
  request.ram_gb = ram > 0 ? std::max<int64_t>(int64_t((uint64_t(ram) + (uint64_t(1) << 29)) >> 30), 1) : 0;
  int64_t initial = 0, fits = 0;
  zpf_memory_request_limits(&request, most, &initial, &fits);
  *typed = int64_t(1) << 30;
  return zpf_memory_request_unit_text(&request, lookup, user, out, capacity);
}
