// What a progress window says, worded once for every frontend (zpfm_text.h):
// an operation's events and result, the status of an archive update and why a
// command is unavailable.
#include "../../abi/archive/zpfm_archive.h"
#include "../../abi/archive/zpfm_operation_mutation.h"
#include "../../abi/mutate/zpfm_mutate_path.h"
#include "../../abi/text/zpfm_language.h"
#include "../../abi/zpfm.h"
#include "../../abi/progress/zpfm_progress.h"
#include "../../abi/commands/zpfm_command_gate.h"
#include "../../abi/launch/zpfm_external.h"
#include "../../abi/schedule/zpfm_schedule.h"
#include "text.hpp"
#include <cerrno>
#include <cstring>
#include <string>

namespace {
// A listed message, and whether it is a failure that fails the operation.
struct Listed {
  std::string text;
  bool fails = false;
};
// An item and its reason on two lines, as upstream's AddError_Code_Name lists
// an input it cannot read.
std::string itemAndReason(const std::string &item, const std::string &reason) {
  return item.empty() ? reason : item + "\n" + reason;
}
// An item's failure in the words of upstream's item list (Extract.rc,
// IDS_EXTRACT_MSG_*, used by SetExtractErrorMessage), which differ from the
// general reasons; any other reason as zpfm_strerror gives it.
std::string itemReason(int64_t result, const zpf::Text &t) {
  switch (result) {
  case ZPFM_ERR_UNSUPPORTED_METHOD:
    return t(ZPF_TEXT("Unsupported compression method"));
  case ZPFM_ERR_DATA:
    return t(ZPF_TEXT("Data error"));
  case ZPFM_ERR_CRC:
    return t(ZPF_TEXT("CRC failed"));
  case ZPFM_ERR_UNAVAILABLE:
    return t(ZPF_TEXT("Unavailable data"));
  case ZPFM_ERR_UNEXPECTED_END:
    return t(ZPF_TEXT("Unexpected end of data"));
  case ZPFM_ERR_DATA_AFTER_END:
    return t(ZPF_TEXT("There are some data after the end of the payload data"));
  case ZPFM_ERR_NO_FORMAT:
    return t(ZPF_TEXT("Is not archive"));
  case ZPFM_ERR_HEADERS:
    return t(ZPF_TEXT("Headers Error"));
  case ZPFM_ERR_WRONG_PASSWORD:
    return t(ZPF_TEXT("Wrong password"));
  default:
    return t(zpfm_strerror(result));
  }
}
Listed listed(int64_t kind, const char *path, int64_t result, const zpf::Text &t) {
  const std::string item = path ? path : "";
  const auto reason = [&] {
    return t(zpfm_strerror(result));
  };
  const auto with = [&](const char *source, bool fails = true) -> Listed {
    return {itemAndReason(item, t(source)), fails};
  };
  switch (kind) {
  case ZPFM_UPDATE_ERROR:
    // The closing event names nothing: the operation's result says it.
    if (item.empty())
      return {};
    return {itemAndReason(item, reason()), true};
  case ZPFM_UPDATE_ITEM_ERROR:
    // As upstream's SetExtractErrorMessage: the reason, then the item, on one row.
    return {itemReason(result, t) + " : " + item, true};
  case ZPFM_UPDATE_ENCRYPTED_ERROR:
    // The same, with the reason's guess, or the handler's own claim.
    return {itemReason(result, t) +
                (result == ZPFM_ERR_WRONG_PASSWORD ? std::string() : " : " + t(ZPF_TEXT("Wrong password?"))) +
                " : " + item,
            true};
  case ZPFM_UPDATE_INPUT_SKIPPED:
    return {itemAndReason(item, reason()), false};
  case ZPFM_UPDATE_MESSAGE:
    return {item, true};
  case ZPFM_UPDATE_DATA_AFTER_END:
    return {t(ZPF_TEXT("There are some data after the end of the payload data")) + " : " + item, false};
  case ZPF_ARCHIVE_LINK_SKIPPED:
    return with(ZPF_TEXT("Symbolic link skipped"), false);
  case ZPF_ARCHIVE_LINK_REJECTED:
    return with(ZPF_TEXT("Cannot store a symbolic link in this archive format"));
  case ZPF_ARCHIVE_SPECIAL_REJECTED:
    return with(ZPF_TEXT("Not a regular file or folder"));
  case ZPF_ARCHIVE_NO_INPUTS:
    return with(ZPF_TEXT("No supported input remains; no archive was created or updated"));
  case ZPF_ARCHIVE_SINGLE_FILE_REQUIRED:
    return with(ZPF_TEXT("Requires single file input; directories should be combined with tar"));
  // A file stored without what was asked of it: listed, and the archive made.
  case ZPF_ARCHIVE_ATIME_UNAVAILABLE:
    return {itemAndReason(item, t(ZPF_TEXT("Cannot preserve the access time: %1"), reason().c_str())), false};
  case ZPF_ARCHIVE_BIRTH_TIME_UNAVAILABLE:
    return with(ZPF_TEXT("Creation time is unavailable"), false);
  case ZPF_ARCHIVE_SOURCE_CHANGED:
    return with(ZPF_TEXT("Changed during compression; the source was kept"), false);
  case ZPF_ARCHIVE_SOURCE_RETAINED: {
    // Why the source was kept: an input left out, a copy that differs, one
    // reached through a link that was followed, or the reason of what failed.
    const std::string why =
        result == ZPF_ARCHIVE_RETAINED_OMISSIONS ? t(ZPF_TEXT("items were left out of the archive"))
        : result == ZPF_ARCHIVE_RETAINED_DIFFERS ? t(ZPF_TEXT("the archive's copy differs from the source"))
        : result == ZPF_ARCHIVE_RETAINED_LINKED  ? t(ZPF_TEXT("it is reached through a symbolic link"))
        : result < 0                             ? reason()
                                                 : std::string();
    if (why.empty())
      return with(ZPF_TEXT("The archive was saved, but the source was not deleted"), false);
    return {itemAndReason(
                item, t(ZPF_TEXT("The archive was saved, but the source was not deleted: %1"), why.c_str())),
            false};
  }
  case ZPF_ARCHIVE_VOLUME_INCOMPLETE:
    return with(ZPF_TEXT("Volume kept after an incomplete compression"), false);
  default:
    return {};
  }
}
// The sentences both frontends show (zpf_frontend_text), by id; NULL for an
// id not listed.
const char *frontend_source(int64_t id) {
  switch (id) {
  case ZPF_FRONTEND_TEXT_MOVE_FOCUS:
    return ZPF_TEXT("Cannot move focus: %1");
  case ZPF_FRONTEND_TEXT_OPEN:
    return ZPF_TEXT("Cannot open %1: %2");
  case ZPF_FRONTEND_TEXT_SORT:
    return ZPF_TEXT("Cannot sort: %1");
  case ZPF_FRONTEND_TEXT_UPDATE_DISPLAY:
    return ZPF_TEXT("Cannot update display: %1");
  case ZPF_FRONTEND_TEXT_SAVE_DISPLAY:
    return ZPF_TEXT("Cannot save display settings");
  case ZPF_FRONTEND_TEXT_COLUMNS_FAILED:
    return ZPF_TEXT("Column settings failed: %1. Changes were not saved.");
  case ZPF_FRONTEND_TEXT_READ_LAYOUT:
    return ZPF_TEXT("Could not read window layout settings");
  case ZPF_FRONTEND_TEXT_OPEN_SAVED:
    return ZPF_TEXT("Could not open saved folder: %1");
  case ZPF_FRONTEND_TEXT_READ_FOLDER_HISTORY:
    return ZPF_TEXT("Could not read folder history: %1");
  case ZPF_FRONTEND_TEXT_SAVE_FOLDER_HISTORY:
    return ZPF_TEXT("Could not save folder history: %1");
  case ZPF_FRONTEND_TEXT_SAVE_BOOKMARK:
    return ZPF_TEXT("Could not save bookmark %1: %2");
  case ZPF_FRONTEND_TEXT_FAVOURITES:
    return ZPF_TEXT("Favourites unavailable: %1");
  case ZPF_FRONTEND_TEXT_REFRESH_FAILED:
    return ZPF_TEXT("Refresh failed");
  case ZPF_FRONTEND_TEXT_REFRESH_STALE:
    return ZPF_TEXT("Refresh failed; displayed rows are stale. Use %2 to retry or open another folder. %1");
  case ZPF_FRONTEND_TEXT_TOTALS:
    return ZPF_TEXT("Calculating folder totals…");
  case ZPF_FRONTEND_TEXT_TOTALS_FAILED:
    return ZPF_TEXT("Cannot calculate folder totals: %1");
  case ZPF_FRONTEND_TEXT_WATCH:
    return ZPF_TEXT("Auto Refresh cannot watch %1: %2. Use %3.");
  case ZPF_FRONTEND_TEXT_PASSWORD_NUL:
    return ZPF_TEXT("The password contains a NUL character.");
  case ZPF_FRONTEND_TEXT_TRASH_FAILED:
    return ZPF_TEXT("Cannot move %1 to Trash.");
  case ZPF_FRONTEND_TEXT_TRY_AGAIN:
    return ZPF_TEXT("Try Again");
  case ZPF_FRONTEND_TEXT_FOR_ALL_ITEMS:
    return ZPF_TEXT("Do this for all current items");
  case ZPF_FRONTEND_TEXT_REMOVE_FOLDER:
    return ZPF_TEXT("Cannot remove folder");
  case ZPF_FRONTEND_TEXT_TEMP_FOLDER:
    return ZPF_TEXT("Cannot create temporary directory.");
  case ZPF_FRONTEND_TEXT_ATTACHMENT_FOLDER:
    return ZPF_TEXT("Cannot create attachment directory.");
  case ZPF_FRONTEND_TEXT_CHANGES_NOT_KEPT:
    return ZPF_TEXT("The changes could not be kept: %1");
  case ZPF_FRONTEND_TEXT_BROWSER:
    return ZPF_TEXT("Could not open %1 in a browser.");
  case ZPF_FRONTEND_TEXT_LICENCE:
    return ZPF_TEXT("ERROR: embedded licence is unavailable.");
  case ZPF_FRONTEND_TEXT_BENCHMARK_START:
    return ZPF_TEXT("Cannot start benchmark: %1");
  case ZPF_FRONTEND_TEXT_BENCHMARK_READ:
    return ZPF_TEXT("Cannot read benchmark: %1");
  case ZPF_FRONTEND_TEXT_FILE_TYPE:
    return ZPF_TEXT("On this system .%1 files are %2.");
  case ZPF_FRONTEND_TEXT_LANGUAGE_RESTART:
    return ZPF_TEXT("Language changes take effect after restarting 7zpfm.");
  // Upstream's boxes say "7-Zip" (its MessageBox calls; IDS_APP_TITLE unused).
  case ZPF_FRONTEND_TEXT_APP_TITLE:
    return ZPF_TEXT("7-Zip");
  case ZPF_FRONTEND_TEXT_SHARED_FILES:
    return ZPF_TEXT(
        "Linux permits shared readers. A file that changes during compression is archived as it was read and listed; this is not a filesystem snapshot. Stop writers for a consistent backup.");
  // 7zFM keeps no Auto Refresh setting (DIVERGENCES.md): worded as its
  // sibling sentences, Sort's and the watch's.
  case ZPF_FRONTEND_TEXT_REFRESH_SETTING:
    return ZPF_TEXT("Cannot read Auto Refresh setting: %1. Use %2.");
  // In Computer's place (upstream's root folder), as the path box's list.
  case ZPF_FRONTEND_TEXT_VOLUMES:
    return ZPF_TEXT("Volumes");
  case ZPF_FRONTEND_TEXT_NO_IDENTITY:
    return ZPF_TEXT("This archive view has no retained operation identity.");
  case ZPF_FRONTEND_TEXT_SOURCE_CHANGED:
    return ZPF_TEXT("Source changed or Cut was already consumed. Select the source again.");
  default:
    return nullptr;
  }
}
// The platform's Refresh key, as the panels' sentences name it: Qt's and
// Swift's words before they came here.
std::string refresh_key(const zpf::Text &t) {
#ifdef __APPLE__
  return t(ZPF_TEXT("Command-R"));
#else
  return t(ZPF_TEXT("Ctrl+R"));
#endif
}
} // namespace

std::string zpf::frontend_text(int64_t id, const char *first, const char *second, const Text &t) {
  const char *source = frontend_source(id);
  if (!source)
    return {};
  // A reason that follows the words, as both frontends said it: the window
  // layout's after ": ", a folder's after " : " (upstream's
  // MessageBox_Error_2Lines joins its two lines so) or on the next line.
  const char *follows = id == ZPF_FRONTEND_TEXT_READ_LAYOUT     ? ": "
                        : id == ZPF_FRONTEND_TEXT_REMOVE_FOLDER ? " : "
                        : id == ZPF_FRONTEND_TEXT_TEMP_FOLDER || id == ZPF_FRONTEND_TEXT_ATTACHMENT_FOLDER
                            ? "\n"
                            : nullptr;
  if (follows)
    return t(source) + (first && *first ? follows + std::string(first) : std::string());
  const std::string words = t(source);
  // The Refresh key is %2, or %3 after the watch's path and reason.
  const bool second_key = id == ZPF_FRONTEND_TEXT_REFRESH_STALE || id == ZPF_FRONTEND_TEXT_REFRESH_SETTING;
  const bool keyed = second_key || id == ZPF_FRONTEND_TEXT_WATCH;
  const std::string key = keyed ? refresh_key(t) : std::string();
  const std::string values[] = {first ? first : "", second_key ? key : second ? second : "", key};
  std::string text;
  for (size_t i = 0; i < words.size(); ++i)
    if (words[i] == '%' && i + 1 < words.size() && words[i + 1] >= '1' && words[i + 1] <= '3')
      text += values[words[++i] - '1'];
    else
      text += words[i];
  return text;
}

extern "C" {
int64_t zpf_frontend_text(int64_t id, const char *first, const char *second, ZpfTextLookup lookup, void *user,
                          char *out, int64_t capacity) {
  if (!frontend_source(id))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::text_entry(out, capacity,
                         [&] { return zpf::frontend_text(id, first, second, {lookup, user}); });
}
int64_t zpf_operation_title_text(int64_t operation, const char *method, int64_t *rows, ZpfTextLookup lookup,
                                 void *user, char *out, int64_t capacity) {
  // Upstream's titles (resource.rc, resourceGui.rc, Extract.rc, resource2.rc)
  // and its ShowCompressionInfo: off for Split and Combine
  // (PanelSplitFile.cpp), a hash of files on disk (PanelCrc.cpp) and the
  // checksum file Generate writes (HashGUI.cpp's HashCalcGUI).
  const char *source = nullptr;
  bool compression = true;
  switch (operation) {
  case ZPF_OPERATION_DELETE:
    source = ZPF_TEXT("Deleting...");
    break;
  case ZPF_OPERATION_COPY:
    source = ZPF_TEXT("Copying...");
    break;
  case ZPF_OPERATION_MOVE:
    source = ZPF_TEXT("Moving...");
    break;
  case ZPF_OPERATION_EXTRACT:
    source = ZPF_TEXT("Extracting");
    break;
  case ZPF_OPERATION_COMPRESS:
    source = ZPF_TEXT("Compressing");
    break;
  case ZPF_OPERATION_TEST:
    source = ZPF_TEXT("Testing");
    break;
  case ZPF_OPERATION_HASH:
    compression = false;
    source = ZPF_TEXT("Checksum calculating...");
    break;
  // Inside an archive, as upstream's CopyTo with one hash method.
  case ZPF_OPERATION_HASH_ARCHIVE:
    source = ZPF_TEXT("Checksum calculating...");
    break;
  // As the 7-Zip submenu's SHA-256 -> name.sha256 runs it (ContextMenu.cpp's
  // kHash_Generate_SHA256, in 7zG's HashCalcGUI).
  case ZPF_OPERATION_GENERATE:
    compression = false;
    source = ZPF_TEXT("Checksum calculating...");
    break;
  case ZPF_OPERATION_SPLIT:
    compression = false;
    source = ZPF_TEXT("Splitting...");
    break;
  case ZPF_OPERATION_COMBINE:
    compression = false;
    source = ZPF_TEXT("Combining...");
    break;
  case ZPF_OPERATION_RENAME:
    source = ZPF_TEXT("Renaming...");
    break;
  // A member's copy for a program (zpfm_external.h): its boxes' title.
  case ZPF_OPERATION_EXTERNAL:
    break;
  // Upstream's IDS_COMMENT, which CPanel::ChangeComment titles its box and
  // refusal with (PanelOperations.cpp).
  case ZPF_OPERATION_COMMENT:
    source = ZPF_TEXT("Comment");
    break;
  default:
    return ZPFM_ERR_INVALID_ARG;
  }
  if (rows)
    *rows = compression ? ZPF_OPERATION_ROWS_COMPRESSION : 0;
  if (operation == ZPF_OPERATION_EXTERNAL)
    return zpf_external_text(ZPF_EXTERNAL_TEXT_TITLE, nullptr, lookup, user, out, capacity);
  const bool named = operation == ZPF_OPERATION_HASH_ARCHIVE && method && *method && strcmp(method, "*") != 0;
  return zpf::text_entry(out, capacity,
                         [&] { return named ? std::string(method) : zpf::Text{lookup, user}(source); });
}
// Upstream's ListViewDialog (CopyToClipboard) and the title of a Test's
// summary: 7zG's for items on disk, the file manager's own in an archive.
int64_t zpf_rows_copy_text(int64_t part, const char *const *rows, int64_t count, ZpfTextLookup lookup,
                           void *user, char *out, int64_t capacity) {
  const bool report = part == ZPF_ROWS_NAME || part == ZPF_ROWS_VALUE;
  const int64_t strings = part == ZPF_ROWS_COPY ? count : report ? 1 : 0;
  if (part < ZPF_ROWS_COPY || part > ZPF_ROWS_TEST_ARCHIVE_TITLE || count < 0 || count > INT64_MAX / 2 ||
      (part != ZPF_ROWS_COPY && count != strings) || (strings && !rows))
    return ZPFM_ERR_INVALID_ARG;
  for (int64_t i = 0; i < (part == ZPF_ROWS_COPY ? 2 * count : strings); ++i)
    if (!rows[i])
      return ZPFM_ERR_INVALID_ARG;
  if (part == ZPF_ROWS_TEST_TITLE)
    return zpf_operation_title_text(ZPF_OPERATION_TEST, nullptr, nullptr, lookup, user, out, capacity);
  if (part == ZPF_ROWS_TEST_ARCHIVE_TITLE)
    return zpf_frontend_text(ZPF_FRONTEND_TEXT_APP_TITLE, nullptr, nullptr, lookup, user, out, capacity);
  return zpf::text_entry(out, capacity, [&] {
    if (report) {
      const std::string row = rows[0];
      const size_t tab = row.rfind('\t');
      return tab == std::string::npos ? (part == ZPF_ROWS_NAME ? row : std::string())
             : part == ZPF_ROWS_NAME  ? row.substr(0, tab)
                                      : row.substr(tab + 1);
    }
    std::string text;
    for (int64_t i = 0; i < count; ++i)
      text.append(rows[2 * i]).append(": ").append(rows[2 * i + 1]).append(1, '\n');
    return text;
  });
}
int64_t zpf_result_text(int64_t result, ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  return zpf::text_entry(out, capacity, [&] { return zpf::Text{lookup, user}(zpfm_strerror(result)); });
}
int64_t zpf_operation_comment_refusal_text(ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  return zpf::text_entry(out, capacity, [&] {
    return zpf::Text{lookup, user}(
        ZPF_TEXT("Comments must contain at most 65535 UTF-8 bytes and no NUL characters."));
  });
}
int64_t zpf_clipboard_changed_text(ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  return zpf::text_entry(out, capacity, [&] {
    return zpf::Text{lookup, user}(
        ZPF_TEXT("Clipboard changed during extraction. The newer clipboard was preserved."));
  });
}
int64_t zpf_schedule_failure_text(ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  return zpf::text_entry(out, capacity, [&] {
    return zpf::Text{lookup, user}(ZPF_TEXT(
        "Scheduling change failed. Foreground retries restoration; cancellation remains available."));
  });
}
int64_t zpf_language_load_error_text(const ZpfLanguageLoad *load, int64_t part, ZpfTextLookup lookup,
                                     void *user, char *out, int64_t capacity) {
  if (!load || load->struct_size != int64_t(sizeof(*load)) || part < 0 || part > 1)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::text_entry(out, capacity, [&] {
    const zpf::Text t{lookup, user};
    std::string text;
    if (load->failure == ZPFM_OK)
      return text;
    if (part == 0)
      return t(ZPF_TEXT("Error in Lang file"));
    // The catalogue, then why, as upstream lists an item and its reason.
    const std::string failed(load->failed, strnlen(load->failed, sizeof(load->failed)));
    if (!failed.empty())
      text = "7zpfm_" + failed + ".ts\n";
    return text + t(zpfm_strerror(load->failure));
  });
}
int64_t zpf_operation_event_text(int64_t *first_listed, int64_t kind, const char *path, int64_t result,
                                 ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const auto message = listed(kind, path, result, {lookup, user});
    const auto needed = zpf::copyText(message.text, out, capacity);
    if (first_listed && !*first_listed && message.fails && result < 0 && needed <= capacity)
      *first_listed = result;
    // An operation that stopped at its result closes with it (an error naming
    // nothing): the window says it once more, as upstream's ends with a
    // message box giving it. The event's text is empty, whole at its size.
    if (first_listed && kind == ZPFM_UPDATE_ERROR && (!path || !*path) && result < 0 &&
        result != ZPFM_ERR_ABORTED)
      *first_listed = ZPFM_OK;
    return needed;
  });
}
int64_t zpf_operation_result_text(int64_t first_listed, int64_t result, ZpfTextLookup lookup, void *user,
                                  char *out, int64_t capacity) {
  return zpf::text_entry(out, capacity, [&] {
    return zpf_progress_result_needs_message(result, first_listed)
               ? zpf::Text{lookup, user}(zpfm_strerror(result))
               : std::string();
  });
}
int64_t zpf_operation_event_changes(int64_t kind, int64_t result) {
  switch (kind) {
  case ZPFM_UPDATE_ITEM:
    if (result == ZPFM_STEP_PATH)
      return ZPF_EVENT_ITEM;
    if (result == ZPFM_STEP_FOLDER)
      return ZPF_EVENT_STATUS;
    return ZPF_EVENT_STATUS | ZPF_EVENT_ITEM;
  case ZPFM_UPDATE_ARCHIVE:
    return ZPF_EVENT_TITLE;
  case ZPFM_UPDATE_SCAN:
  case ZPFM_UPDATE_COMPRESS:
  case ZPFM_UPDATE_DELETE:
  case ZPF_ARCHIVE_SOURCE_DELETED:
  case ZPFM_UPDATE_COMMIT_BEGIN:
  case ZPF_ARCHIVE_VOLUME_READY:
    return ZPF_EVENT_STATUS | ZPF_EVENT_ITEM;
  default:
    return 0;
  }
}
int64_t zpf_operation_event_status(int64_t kind, const char *path, int64_t result, ZpfTextLookup lookup,
                                   void *user, char *out, int64_t capacity) {
  return zpf::text_entry(out, capacity, [&]() -> std::string {
    const zpf::Text t{lookup, user};
    if (kind == ZPFM_UPDATE_ITEM) {
      // Upstream's words for an item's step: extraction's ask modes
      // (ExtractCallback.cpp PrepareOperation), an update's operations
      // (UpdateCallbackGUI2.cpp k_UpdNotifyLangs), a hash's folder
      // (PanelCrc.cpp SetStatus).
      switch (result) {
      case ZPFM_STEP_EXTRACTING:
        return t(ZPF_TEXT("Extracting"));
      case ZPFM_STEP_TESTING:
        return t(ZPF_TEXT("Testing"));
      case ZPFM_STEP_SKIPPING:
        return t(ZPF_TEXT("Skipping"));
      case ZPFM_STEP_READING:
        return t(ZPF_TEXT("Reading"));
      case ZPFM_STEP_ADDING:
        return t(ZPF_TEXT("Adding"));
      case ZPFM_STEP_UPDATING:
        return t(ZPF_TEXT("Updating"));
      case ZPFM_STEP_ANALYZING:
        return t(ZPF_TEXT("Analyzing"));
      case ZPFM_STEP_REPLICATING:
        return t(ZPF_TEXT("Replicating"));
      case ZPFM_STEP_REPACKING:
        return t(ZPF_TEXT("Repacking"));
      case ZPFM_STEP_DELETING:
        return t(ZPF_TEXT("Deleting"));
      case ZPFM_STEP_HEADER:
        return t(ZPF_TEXT("Header creating"));
      case ZPFM_STEP_FOLDER:
        return path ? std::string(path) : std::string();
      default:
        return std::string();
      }
    }
    switch (kind) {
    case ZPFM_UPDATE_SCAN:
      return t(ZPF_TEXT("Scanning..."));
    case ZPFM_UPDATE_COMPRESS:
      return t(ZPF_TEXT("Compressing"));
    case ZPFM_UPDATE_DELETE:
      return t(ZPF_TEXT("Deleting"));
    case ZPF_ARCHIVE_SOURCE_DELETED:
      return t(ZPF_TEXT("Removing"));
    case ZPFM_UPDATE_COMMIT_BEGIN:
    case ZPF_ARCHIVE_VOLUME_READY:
      return t(ZPF_TEXT("Moving..."));
    default:
      return std::string();
    }
  });
}
int64_t zpf_operation_mutation_reason_text(int64_t reason, ZpfTextLookup lookup, void *user, char *out,
                                           int64_t capacity) {
  return zpf::text_entry(out, capacity, [&] {
    const zpf::Text t{lookup, user};
    switch (reason) {
    case ZPF_OPERATION_MUTATION_PARSER:
      return t(ZPF_TEXT("Parser views are read-only."));
    case ZPF_OPERATION_MUTATION_READ_ONLY:
      return t(ZPF_TEXT("The selected archive handler is read-only."));
    case ZPF_OPERATION_MUTATION_UNADDRESSABLE:
      return t(ZPF_TEXT("The selected archive view cannot be updated by member name."));
    case ZPF_OPERATION_MUTATION_LINK_SOURCE:
      return t(ZPF_TEXT("An archive that is a symbolic link cannot be changed."));
    case ZPF_OPERATION_MUTATION_PARENT_READ_ONLY:
      return t(ZPF_TEXT("An enclosing archive is read-only."));
    case ZPF_OPERATION_MUTATION_SINGLE_STREAM:
      return t(
          ZPF_TEXT("This archive type holds a single item: items cannot be added, deleted or made in it."));
    // Upstream's own words when an update meets these (Update.cpp).
    case ZPF_OPERATION_MUTATION_VOLUMES:
      return t(ZPF_TEXT("Updating for multivolume archives is not implemented"));
    case ZPF_OPERATION_MUTATION_TAIL:
      return t(ZPF_TEXT("There is some data block after the end of the archive"));
    case ZPF_OPERATION_MUTATION_FILE_READ_ONLY:
      return t(ZPF_TEXT("The file is read-only"));
    case ZPFM_ERR_CHANGED:
      return t(ZPF_TEXT("Archive source changed. Reopen the archive and select the items again."));
    default:
      return t(ZPF_TEXT("Operation is not supported."));
    }
  });
}
int64_t zpf_mutate_failure_text(int64_t operation, const char *name, int64_t result, int64_t error,
                                int64_t part, ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  if (operation < ZPFM_MUTATE_RENAME || operation > ZPF_MUTATE_COMMENT || part < 0 || part > 1)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::text_entry(out, capacity, [&] {
    const zpf::Text t{lookup, user};
    // Upstream's titles (PanelOperations.cpp; ChangeComment's "Set Comment
    // Error"), the item, then the reason: the system's, a folder on the way
    // that is a link, or the result's; for a comment, a descript.ion that
    // cannot be read.
    if (part == 0)
      return t(operation == ZPFM_MUTATE_RENAME          ? ZPF_TEXT("Error Renaming File or Folder")
               : operation == ZPFM_MUTATE_DELETE        ? ZPF_TEXT("Error Deleting File or Folder")
               : operation == ZPFM_MUTATE_CREATE_FOLDER ? ZPF_TEXT("Error Creating Folder")
               : operation == ZPFM_MUTATE_CREATE_FILE   ? ZPF_TEXT("Error Creating File")
                                                        : ZPF_TEXT("Set Comment Error"));
    const std::string reason =
        error == ELOOP ? t(ZPF_TEXT("The folder is a symbolic link"))
        : error        ? zpf::error_text((int)error, t)
        : operation == ZPF_MUTATE_COMMENT && result == ZPFM_ERR_DATA
            ? t(ZPF_TEXT("The folder's descript.ion file cannot be read as comments; it is left as it is."))
        : operation == ZPF_MUTATE_COMMENT && result == ZPFM_ERR_NOT_SUPPORTED
            ? t(ZPF_TEXT("The folder's descript.ion file cannot hold a comment for this name."))
            : t(zpfm_strerror(result));
    return itemAndReason(name ? name : "", reason);
  });
}
int64_t zpf_command_gate_text(int64_t reason, int64_t detail, ZpfTextLookup lookup, void *user, char *out,
                              int64_t capacity) {
  if (reason == 14 || reason == 15)
    return zpf_operation_mutation_reason_text(reason == 14 ? ZPFM_ERR_CHANGED : detail, lookup, user, out,
                                              capacity);
  return zpf::text_entry(out, capacity, [&] {
    const zpf::Text t{lookup, user};
    switch (reason) {
    case 0:
      return std::string();
    case 4:
      return t(ZPF_TEXT("Read-only"));
    case 6:
    case 7:
      return t(ZPF_TEXT("You must select one file"));
    case 9:
      return t(ZPF_TEXT("Diff requires a configured external program and a filesystem or archive panel"));
    // Upstream's answer when a command needs items (IDS_SELECT_FILES).
    case 16:
    case 17:
      return t(ZPF_TEXT("You must select one or more files"));
    case 18:
      return t(ZPF_TEXT("Items cannot be moved out of an archive inside another archive."));
    case 20:
      return t(ZPF_TEXT("The clipboard holds no files."));
    default:
      // Upstream's answer when a command cannot run here.
      return t(ZPF_TEXT("Operation is not supported."));
    }
  });
}
int64_t zpf_command_reason_text(int64_t reason, ZpfTextLookup lookup, void *user, char *out,
                                int64_t capacity) {
  return zpf_command_gate_text(reason, 0, lookup, user, out, capacity);
}
}
