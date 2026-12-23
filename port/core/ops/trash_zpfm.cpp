// Delete shared by both frontends (port/abi/trash/zpfm_trash.h): the Trash
// run's sequencing, whether Delete uses the Trash, its question, and the
// permanent delete of a folder's items.
#include "../../abi/trash/zpfm_trash.h"
#include "../../abi/mutate/zpfm_mutate_path.h"
#include "../../abi/zpfm_settings.h"
#include "../../abi/options/zpfm_options.h"
#include "operation_end.hpp"
#include "../models/text.hpp"
#include <string>

namespace {
bool valid(const ZpfTrashRun *run) {
  return run && run->struct_size == static_cast<int64_t>(sizeof(ZpfTrashRun)) && run->count >= 0 &&
         run->item >= 0 && run->item <= run->count && run->result <= 0;
}
} // namespace

extern "C" int64_t zpf_trash_abi_version(void) {
  return ZPF_TRASH_ABI_VERSION;
}

extern "C" int64_t zpf_trash_begin(ZpfTrashRun *run, int64_t count) {
  if (!run || run->struct_size != static_cast<int64_t>(sizeof(ZpfTrashRun)) || count < 0)
    return ZPFM_ERR_INVALID_ARG;
  *run = ZpfTrashRun{sizeof(ZpfTrashRun), count, 0, 0, 0, 0, 0, ZPFM_OK};
  return ZPFM_OK;
}

extern "C" int64_t zpf_trash_result(ZpfTrashRun *run, int64_t result) {
  if (!valid(run) || zpf_trash_done(run) || result > 0)
    return ZPFM_ERR_INVALID_ARG;
  // Out of memory ends the operation, reported (the product rules): never a
  // question, a skipped item or a later item moved.
  if (result == ZPFM_ERR_NO_MEM)
    return run->result = result;
  if (result == ZPFM_OK) {
    ++run->moved;
    ++run->item;
    return ZPF_TRASH_NEXT;
  }
  if (!run->skip_all)
    return ZPF_TRASH_ASK;
  ++run->skipped;
  ++run->item;
  return ZPF_TRASH_NEXT;
}

extern "C" int64_t zpf_trash_answer(ZpfTrashRun *run, int64_t answer, int64_t all) {
  if (!valid(run) || zpf_trash_done(run))
    return ZPFM_ERR_INVALID_ARG;
  switch (answer) {
  case ZPF_TRASH_TRY_AGAIN:
    return ZPF_TRASH_NEXT;
  case ZPF_TRASH_SKIP:
    ++run->skipped;
    ++run->item;
    run->skip_all = all ? 1 : 0;
    return ZPF_TRASH_NEXT;
  case ZPF_TRASH_CANCEL:
    run->cancelled = 1;
    return ZPF_TRASH_NEXT;
  default:
    return ZPFM_ERR_INVALID_ARG;
  }
}

extern "C" int64_t zpf_trash_done(const ZpfTrashRun *run) {
  return !run || run->cancelled || run->result || run->item >= run->count ? 1 : 0;
}

extern "C" int64_t zpf_delete_uses_trash(int64_t permanent) {
  if (permanent)
    return 0;
  // A preference that cannot be read keeps the Trash, its default
  // (zpf_option): nothing is deleted permanently for want of it.
  ZpfmSetting preference{};
  const auto rc = zpfm_settings_get("Options/UseTrash", ZPFM_SETTING_BOOL, &preference, nullptr, 0);
  int64_t trash = 1;
  zpf_option_number("Options/UseTrash", rc, preference.number, 0, &trash);
  return trash != 0 ? 1 : 0;
}

extern "C" int64_t zpf_delete_question_text(int64_t trash, int64_t count, const char *name, int64_t folder,
                                            int64_t part, ZpfTextLookup lookup, void *user, char *out,
                                            int64_t capacity) {
  if (count < 1 || part < 0 || part > 1 || (count == 1 && !name) || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    // Upstream's DeleteItems: one file, one folder or several items, each
    // with its title; worded for the Trash when the items go there.
    if (part == 0)
      return zpf::copyText(t(count > 1 ? ZPF_TEXT("Confirm Multiple File Delete")
                             : folder  ? ZPF_TEXT("Confirm Folder Delete")
                                       : ZPF_TEXT("Confirm File Delete")),
                           out, capacity);
    const char *source =
        count > 1 ? (trash ? ZPF_TEXT("Are you sure you want to move these {0} items to the Trash?")
                           : ZPF_TEXT("Are you sure you want to delete these {0} items?"))
        : folder
            ? (trash
                   ? ZPF_TEXT(
                         "Are you sure you want to move the folder '{0}' and all its contents to the Trash?")
                   : ZPF_TEXT("Are you sure you want to delete the folder '{0}' and all its contents?"))
            : (trash ? ZPF_TEXT("Are you sure you want to move '{0}' to the Trash?")
                     : ZPF_TEXT("Are you sure you want to delete '{0}'?"));
    std::string text = t(source);
    const std::string value = count > 1 ? std::to_string(count) : std::string(name);
    const auto at = text.find("{0}");
    if (at != std::string::npos)
      text.replace(at, 3, value);
    return zpf::copyText(text, out, capacity);
  });
}

extern "C" int64_t zpf_delete_items(const char *root, const char *const *names, int64_t count,
                                    const ZpfmUpdateCallbacks *callbacks) {
  if (!root || !names || count < 1 ||
      (callbacks && (callbacks->struct_size != sizeof(*callbacks) ||
                     callbacks->read.struct_size != sizeof(callbacks->read))))
    return ZPFM_ERR_INVALID_ARG;
  for (int64_t i = 0; i < count; ++i)
    if (!names[i])
      return ZPFM_ERR_INVALID_ARG;
  const ZpfmReadCallbacks *read = callbacks ? &callbacks->read : nullptr;
  // Upstream's SetTotal and SetCompleted, a stop checked between items.
  auto progress = [&](int64_t done) {
    return read && read->progress && read->progress(read->user, count, -1, done, -1) ? ZPFM_ERR_ABORTED
                                                                                     : ZPFM_OK;
  };
  const zpf::OperationEnd end(callbacks);
  return end(zpf::entry([&]() -> int64_t {
    for (int64_t i = 0; i < count; ++i) {
      if (const auto stop = progress(i))
        return stop;
      int64_t error = 0;
      const auto result = zpf_mutate_path(root, ZPFM_MUTATE_DELETE, names[i], nullptr, &error);
      if (result == ZPFM_OK)
        continue;
      // As upstream's CFSFolder::Delete, the first failure stops the run; it
      // is listed with its item.
      if (callbacks && callbacks->event) {
        std::string text(256, '\0');
        auto n =
            zpf_mutate_failure_text(ZPFM_MUTATE_DELETE, names[i], result, error, 1, zpf::user_lookup_call,
                                    nullptr, text.data(), static_cast<int64_t>(text.size()));
        if (n > static_cast<int64_t>(text.size())) {
          text.resize(static_cast<size_t>(n));
          n = zpf_mutate_failure_text(ZPFM_MUTATE_DELETE, names[i], result, error, 1, zpf::user_lookup_call,
                                      nullptr, text.data(), n);
        }
        if (n < 0)
          return n;
        text.resize(static_cast<size_t>(n - 1));
        callbacks->event(callbacks->read.user, ZPFM_UPDATE_MESSAGE, text.c_str(), result);
      }
      return result;
    }
    // Every item went: a stop asked for now changes nothing.
    progress(count);
    return ZPFM_OK;
  }));
}
