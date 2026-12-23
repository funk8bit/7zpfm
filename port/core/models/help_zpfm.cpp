// The built-in Help's shared paragraphs (text/zpfm_text.h, zpf_help_text).
// Upstream opens its local manual (HelpUtils.cpp, 7-zip.chm), which 7zpfm
// cannot ship from its sources; this guide works offline as that one does,
// and each frontend adds only what is its platform's after these.
#include "../../abi/text/zpfm_text.h"
#include "text.hpp"

extern "C" int64_t zpf_help_text(int64_t topic, ZpfTextLookup lookup, void *user, char *out,
                                 int64_t capacity) {
  // The contents: a paragraph each, each its own message.
  static const char *const contents[] = {
      ZPF_TEXT(
          "Select files, then use Add to create an archive, Extract to unpack, or Test to verify. F1 opens Help."),
      ZPF_TEXT(
          "Open enters folders and recognized archives. Open Inside forces archive opening; Open Outside uses the default application. Use Up One Level to return. View > 2 Panels switches between one and two panes."),
      ZPF_TEXT(
          "Copy To (F5) and Move To (F6) operate on selected items. Review destinations and replacement prompts before continuing. Progress dialogs report errors; cancellation may leave partial output. Dragging and Copy/Cut/Paste transfer items to another pane or application. Right-click or Shift+F10 opens selection-aware context actions."),
      ZPF_TEXT(
          "Archive View/Edit opens a recovery copy. Close the external file and confirm before writing changes back. Archive Diff uses copies without writeback. Retain recovery files until you have finished with them."),
      ZPF_TEXT(
          "Tools > Options configures panel behavior, working folders and viewer/editor commands. Apply saves without closing; Cancel does not undo earlier Apply. Unavailable platform features are disabled with explanations. Extract, Add to Archive and Benchmark provide their own Help."),
      ZPF_TEXT(
          "Tools > Delete Temporary Files lists 7zpfm's temporary files by session. Delete removes the chosen items of sessions that have ended, mail attachments and recovery files after a second confirmation. Close external documents before deleting. Compress and email opens a compose window with an attachment; it never sends automatically."),
      ZPF_TEXT("This built-in guide works offline. Help leaves your files and settings unchanged."),
  };
  static const char *const texts[] = {
      nullptr,
      ZPF_TEXT(
          "Choose archive name and format, compression level and optional password. Advanced options affect supported formats only. Cancel leaves the archive unchanged."),
      ZPF_TEXT(
          "Choose the destination, path mode and overwrite policy. A password may be required. Existing files follow the selected overwrite policy; review the result for errors."),
      ZPF_TEXT(
          "Options configures file-manager behavior, viewer/editor commands, language and desktop integration. Apply saves without closing; Cancel does not undo earlier Apply. Unavailable platform features are disabled with explanations."),
      ZPF_TEXT(
          "Benchmark measures LZMA compression and decompression. Speed is KB/s; Rating is GIPS. Stop preserves results; Restart applies the selected dictionary, threads and passes."),
      ZPF_TEXT(
          "Store symbolic links (tar and wim) stores each link as a link. Otherwise a link is stored as what it leads to; one that leads nowhere, or back into a folder it is in, is left out and listed. Store hard links (tar and wim) stores a file with several names once.\n\nA time is set with its box (:); otherwise the format's default applies. The precision applies to the times the format stores. Set archive time to latest file time gives the archive the newest time of its items.\n\nThe choices are remembered for each format, the links and the access time for every format. Alternate data streams and file security are unavailable, and on macOS so is keeping access times while files are read."),
      ZPF_TEXT(
          "Delete Temporary Files lists the temporary files 7zpfm keeps, by session: the exports of drags and copies out of archives, mail attachments and recovery copies. Enter opens a folder or a file, and <-- goes up. Delete removes the chosen items of sessions that have ended, mail attachments and recovery copies after a second confirmation. The files of a 7zpfm that still runs, and anything 7zpfm did not make, are kept. Close the documents other programs have open from these folders before deleting."),
  };
  if (topic < ZPF_HELP_CONTENTS || topic > ZPF_HELP_TEMP || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::string text;
    if (topic == ZPF_HELP_CONTENTS)
      for (const auto *paragraph : contents)
        text += (text.empty() ? "" : "\n\n") + t(paragraph);
    else
      text = t(texts[topic]);
    return zpf::copyText(text, out, capacity);
  });
}
