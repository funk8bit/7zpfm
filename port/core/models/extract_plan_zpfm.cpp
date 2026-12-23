// Extract's plans, "SHA-256 -> name.sha256"'s and Add's
// (commands/zpfm_command_plan.h): what upstream's CPanel::ExtractArchives and
// its context menu's ExtractArchives and CalcChecksum string together
// (PanelOperations.cpp, ContextMenu.cpp, ExtractGUI.cpp): the folder proposed
// and the name shown, the dialog's title, the folder each runs into, the
// panel listed again; and CPanel::AddToArchive's, CompressFiles' and
// CompressDropFiles' (Panel.cpp, ContextMenu.cpp, PanelDrag.cpp,
// UpdateGUI.cpp, Update.cpp): the archive proposed, one file or several, the
// dialog or the defaults, the attachment made, mailed and removed; then
// CApp::OnCopy's for Copy To and Move To (App.cpp), DeleteItems' for
// Delete, RenameFile's, CreateFolder's, CreateFile's and ChangeComment's
// (PanelOperations.cpp), Link's three rules (LinkDialog.cpp), Split's and
// Combine's checks (PanelSplitFile.cpp), 7zpfm's own Copy, Cut and Paste of
// files, what CDropTarget::Drop does once the drop is decided and how a drag
// ends (PanelDrag.cpp), and what OpenItemInArchive does once the external
// file's program has ended (PanelItemOpen.cpp).
#include "command_plan.hpp"
#include "../../abi/archive/zpfm_archive.h"
#include "../../abi/archive/zpfm_compress.h"
#include "../../abi/archive/zpfm_compress_advanced.h"
#include "../../abi/commands/zpfm_command_gate.h"
#include "../../abi/display/zpfm_display.h"
#include "../../abi/launch/zpfm_external.h"
#include "../../abi/link/zpfm_link.h"
#include "../../abi/mutate/zpfm_mutate_path.h"
#include "../../abi/naming/zpfm_naming.h"
#include "../../abi/parts/zpfm_file_parts.h"
#include "../../abi/tree/zpfm_tree.h"
#include "../../abi/archive/zpfm_operation_identity.h"
#include "../../abi/archive/zpfm_operation_mutation.h"
#include "../../abi/transfer/zpfm_transfer_run.h"
#include "../../abi/transfer/zpfm_transfer_target.h"
#include "../../abi/trash/zpfm_trash.h"
#include "../ops/zpf_folder.h"
#include "../os/fatal_exit.hpp"
#include "../os/os_edge.hpp"
#include "volume_sizes.hpp"
#ifdef __linux__
#include "../../abi/linux/zpfm_linux_process.h"
#endif
#include <cerrno>
#include <utility>
#include <vector>

namespace {
// A naming function's result (zpfm_naming.h: the length without the NUL); a
// failure, out of memory among them, is thrown.
template <class Fill> std::string named(const Fill &fill) {
  const int64_t length = fill(nullptr, 0);
  if (length < 0)
    throw length;
  std::string out(size_t(length) + 1, '\0');
  if (const int64_t filled = fill(&out[0], length + 1); filled != length)
    throw filled < 0 ? filled : int64_t(ZPFM_ERR_INTERNAL);
  out.resize(size_t(length));
  return out;
}
std::string joined(const std::string &folder, const std::string &name) {
  return folder + (folder.size() > 1 ? "/" : "") + name;
}
std::string leafOf(const std::string &path) {
  return path.substr(path.rfind('/') + 1);
}
// What a plan reads of a panel as it is made: its folder (shown, the path the
// panel shows, else the folder's own), whether that is on disk, an archive's
// view or Volumes, and the names of the items what selects, with their
// indices in its listing.
struct Panel {
  std::string path;
  bool disk = false, view = false, volumes = false;
  std::vector<std::string> names;
  std::vector<int64_t> indices;
  Panel() = default;
  Panel(ZpfmFolder *folder, int64_t what, const char *shown = nullptr) {
    ZpfmProp p{};
    std::string text(256, '\0');
    int64_t r = zpfm_folder_get_prop(folder, ZPFM_FOLDER_PROP_PROVIDER, &p, nullptr, 0);
    if (r != ZPFM_OK)
      throw r;
    disk = p.v.i64 == ZPFM_PROVIDER_FS;
    view = p.v.i64 == ZPFM_PROVIDER_ARCHIVE_ROOT || p.v.i64 == ZPFM_PROVIDER_ARCHIVE_INSIDE;
    volumes = p.v.i64 == ZPFM_PROVIDER_VOLUMES;
    if (shown) {
      path = shown;
    } else {
      if ((r = zpfm_folder_get_prop(folder, ZPFM_FOLDER_PROP_PATH, &p, &text[0], int64_t(text.size()))) > 0) {
        text.resize(size_t(r));
        r = zpfm_folder_get_prop(folder, ZPFM_FOLDER_PROP_PATH, &p, &text[0], r);
      }
      if (r != ZPFM_OK || p.kind != ZPFM_KIND_STR)
        throw r ? r : int64_t(ZPFM_ERR_INTERNAL);
      path = p.v.str;
    }
    if (what < 0)
      return;
    int64_t count = 0;
    if ((r = zpf_display_selection(folder, what, nullptr, 0, &count)) != ZPFM_OK)
      throw r;
    std::vector<int64_t> items(static_cast<size_t>(count));
    if ((r = zpf_display_selection(folder, what, items.data(), count, &count)) != ZPFM_OK)
      throw r;
    for (size_t i = 0; i < items.size() && i < size_t(count); ++i) {
      if ((r = zpf_item_prop(folder, items[i], ZPFM_ITEM_PROP_NAME, &p, text)) != ZPFM_OK ||
          p.kind != ZPFM_KIND_STR)
        throw r ? r : int64_t(ZPFM_ERR_INTERNAL);
      names.push_back(p.v.str);
      indices.push_back(items[i]);
    }
  }
};
zpf::PlanStep step(int64_t kind, int64_t what, int64_t panel, int64_t flags, std::string path,
                   std::string name = std::string()) {
  zpf::PlanStep s;
  s.kind = kind;
  s.what = what;
  s.panel = panel;
  s.flags = flags;
  s.path = std::move(path);
  s.name = std::move(name);
  return s;
}

// A desktop action's archives (input.items): absolute paths on disk, each
// its own name below no folder, as Flat View's names hold their folders.
Panel archivesOf(const ZpfPlanInput &input, int64_t which) {
  if (input.folder || input.count <= 0 || !which)
    throw int64_t(ZPFM_ERR_INVALID_ARG);
  Panel p;
  p.disk = true;
  for (int64_t i = 0; i < input.count; ++i) {
    if (!input.items[i] || input.items[i][0] != '/')
      throw int64_t(ZPFM_ERR_INVALID_ARG);
    p.names.push_back(input.items[i]);
  }
  return p;
}

// which: 0 for the toolbar's Extract, else the 7-Zip submenu's
// ZPF_SEVENZIP_EXTRACT, _EXTRACT_HERE or _EXTRACT_TO.
class ExtractPlan final : public zpf::Planner {
public:
  ExtractPlan(const ZpfPlanInput &input, int64_t which)
      : which(which), panel(input.panel),
        source(input.items ? archivesOf(input, which)
                           : Panel(input.folder, which ? ZPFM_SEL_OPERATED : ZPFM_SEL_OPERATED_SMART,
                                   input.argument)) {
    // In an archive's view the toolbar's Extract is Copy To, as upstream's.
    if (!source.disk && (!source.view || !which))
      throw int64_t(ZPFM_ERR_INVALID_ARG);
    // On disk, one archive is extracted beside it, in the folder Flat View
    // lists it from (CPanel::ExtractArchives' GetSubFolderNameForExtract2),
    // and the 7-Zip submenu's beside the first (ContextMenu.cpp's
    // folderPrefix; a desktop action's archives, the first's folder).
    std::string beside = source.path;
    if (source.disk && !source.names.empty() && (which || source.names.size() == 1))
      if (const size_t slash = source.names[0].rfind('/'); slash != std::string::npos)
        beside = joined(source.path, source.names[0].substr(0, slash ? slash : 1));
    base = named([&](char *out, int64_t capacity) {
      const int64_t size = zpf_extract_proposal(beside.c_str(), source.view, nullptr, out, capacity);
      return size > 0 ? size - 1 : size; // ZPFM_TEXT_RESULT counts the NUL
    });
    // Upstream's subfolder name (GetSubFolderNameForExtract): the archive's,
    // the view's archive folder's, or '*', each archive's.
    if (source.view || source.names.size() == 1)
      name = named([&](char *out, int64_t capacity) {
        return zpf_extract_folder_name(leafOf(source.view ? source.path : source.names[0]).c_str(), out,
                                       capacity);
      });
    else
      name = "*";
  }
  zpf::PlanStep next(int64_t result, const char *text, const zpf::Text &t) override {
    switch (at++) {
    case 0:
      if (source.names.empty())
        return {};
      if (which == 0 || which == ZPF_SEVENZIP_EXTRACT)
        return dialog(t);
      ++at;
      if (which == ZPF_SEVENZIP_EXTRACT_HERE)
        return run(base, "", 0);
      // Extract to "name/": several archives into each one's folder, '*'.
      return run(several() ? joined(base, "*") : base, several() ? "" : name, eliminates());
    case 1:
      if (result == ZPF_PLAN_CANCEL || result < 0)
        return {};
      if (!text)
        throw int64_t(ZPFM_ERR_INVALID_ARG);
      return run(text, "", 0);
    case 2:
      return step(ZPF_PLAN_LIST, 0, panel, 0, "");
    default:
      return {};
    }
  }

private:
  bool several() const { return source.disk && source.names.size() > 1; }
  zpf::PlanStep dialog(const zpf::Text &t) const {
    // Upstream's title (ExtractDialog.cpp): "Extract", and " : " with the
    // archive's path when there is one; a view's names, joined; either
    // isolated from right-to-left words (zpf::isolated).
    std::string title = t(ZPF_TEXT("Extract"));
    if (source.view) {
      std::string names;
      for (size_t i = 0; i < source.names.size(); ++i)
        names += (i ? ", " : "") + source.names[i];
      title += " : " + zpf::isolated(names, title);
    } else if (!several())
      title += " : " + zpf::isolated(joined(source.path, source.names[0]), title);
    zpf::PlanStep s = step(ZPF_PLAN_DIALOG, ZPF_EXTRACT_PLAN_DIALOG, panel,
                           several() ? ZPF_EXTRACT_PLAN_BATCH : 0, base, name);
    s.title = std::move(title);
    return s;
  }
  zpf::PlanStep run(std::string into, std::string leaf, int64_t flags) const {
    return step(ZPF_PLAN_RUN, ZPF_EXTRACT_PLAN_RUN, panel, flags, std::move(into), std::move(leaf));
  }
  static int64_t eliminates() {
    const int64_t r = zpf_extract_to_eliminates();
    if (r < 0)
      throw r;
    return r ? ZPF_EXTRACT_PLAN_ELIM_DUP : 0;
  }
  const int64_t which, panel;
  const Panel source;
  std::string base, name;
  int at = 0;
};

class GeneratePlan final : public zpf::Planner {
public:
  explicit GeneratePlan(const ZpfPlanInput &input) : panel(input.panel) {
    const Panel source(input.folder, ZPFM_SEL_OPERATED, input.argument);
    if (!source.disk)
      throw int64_t(ZPFM_ERR_INVALID_ARG);
    std::vector<std::string> paths;
    for (const auto &item : source.names)
      paths.push_back(joined(source.path, item));
    std::vector<const char *> items;
    for (const auto &item : paths)
      items.push_back(item.c_str());
    // Upstream's generate name: CreateArchiveName for a hash, ".sha256".
    if (!items.empty())
      output = joined(source.path, named([&](char *out, int64_t capacity) {
                                     return zpf_archive_default_name(items.data(), int64_t(items.size()), 1,
                                                                     out, capacity);
                                   }) + ".sha256");
  }
  zpf::PlanStep next(int64_t, const char *, const zpf::Text &) override {
    switch (at++) {
    case 0:
      return output.empty()
                 ? zpf::PlanStep()
                 : step(ZPF_PLAN_RUN, ZPF_GENERATE_PLAN_RUN, panel, ZPF_GENERATE_PLAN_MERGE, output);
    case 1:
      return step(ZPF_PLAN_LIST, 0, panel, 0, "");
    default:
      return {};
    }
  }

private:
  const int64_t panel;
  std::string output;
  int at = 0;
};

// A text the core words with the lookup's (ZPFM_TEXT_RESULT, the NUL counted).
template <class Fill> std::string worded(const Fill &fill) {
  return named([&](char *out, int64_t capacity) {
    const int64_t size = fill(out, capacity);
    return size > 0 ? size - 1 : size;
  });
}
std::string folderOf(const std::string &path) {
  const size_t slash = path.rfind('/');
  return slash == std::string::npos ? std::string() : path.substr(0, slash ? slash : 1);
}

// Add's: the toolbar's and the 7-Zip submenu's (format "" for the dialog's,
// else Add to "name.7z" and the like), and a drop's (input.items).
class AddPlan final : public zpf::Planner {
public:
  AddPlan(const ZpfPlanInput &input, const char *format, bool email, const zpf::Text &t)
      : panel(input.panel), format(format), email(email) {
    std::vector<std::string> names;
    if (input.items) {
      // A drop (CompressDropFiles): the folder above them all, each item
      // stored under its own name; the archive in the drop's folder.
      if (input.folder || input.count <= 0 || !input.argument)
        throw int64_t(ZPFM_ERR_INVALID_ARG);
      for (int64_t i = 0; i < input.count; ++i)
        if (!input.items[i] || input.items[i][0] != '/')
          throw int64_t(ZPFM_ERR_INVALID_ARG);
      source = folderOf(input.items[0]);
      for (int64_t i = 0; i < input.count; ++i)
        while (source != "/" && std::string(input.items[i]).rfind(source + "/", 0) != 0)
          source = folderOf(source);
      for (int64_t i = 0; i < input.count; ++i)
        names.push_back(std::string(input.items[i]).substr(source == "/" ? 1 : source.size() + 1));
      folder = input.argument;
    } else {
      const Panel here(input.folder, ZPFM_SEL_OPERATED, input.argument);
      if (!here.disk)
        throw int64_t(ZPFM_ERR_INVALID_ARG);
      source = folder = here.path;
      names = here.names;
      // Tree view: Delete files after compression asks about hidden items.
      if (const int64_t r = zpf_tree_question(input.folder, "ZPF_ADD_DELETE_AFTER", &hidden))
        throw r;
      if (hidden > 0)
        if (const int64_t r = zpf_display_selection(input.folder, ZPF_SEL_OPERATED_SHOWN, nullptr, 0, &shown))
          throw r;
    }
    if (names.empty())
      return;
    empty = false;
    std::vector<std::string> paths;
    std::vector<const char *> items, list;
    for (const auto &name : names) {
      paths.push_back(joined(source, name));
      items.push_back(name.c_str());
    }
    for (const auto &path : paths)
      list.push_back(path.c_str());
    // One file as upstream's UpdateGUI tells it: one item that is not a
    // folder, a link taken as itself; one that cannot be examined says why.
    single = zpf_compress_single_input(source.c_str(), items.data(), int64_t(items.size()));
    if (single == ZPFM_ERR_NO_MEM)
      throw single; // out of memory ends the command
    if (single < 0) {
      failure = names[0] + " : " + worded([&](char *out, int64_t capacity) {
                  return zpf_result_text(single, t.lookup, t.user, out, capacity);
                });
      return;
    }
    // Upstream's name for the items (CreateArchiveName), with the format's
    // extension; the dialog's is 7z's, which it renames for its format.
    const std::string stem = named([&](char *out, int64_t capacity) {
      return zpf_archive_default_name(list.data(), int64_t(list.size()), 0, out, capacity);
    });
    const char *extension = zpf_archive_extension(*format ? format : "7z");
    if (!extension)
      throw int64_t(ZPFM_ERR_INVALID_ARG);
    archive = joined(folder, stem + "." + extension);
    // gzip, bzip2 and xz name the archive after the file, without the folder
    // a Flat View item's name holds.
    if (single == 1)
      leaf = leafOf(names[0]);
  }
  zpf::PlanStep next(int64_t result, const char *text, const zpf::Text &t) override {
    for (;;)
      switch (at) {
      case Start:
        if (empty)
          return {};
        if (!failure.empty()) {
          at = Done;
          return say(t, failure);
        }
        at = Chosen;
        return chooser(t);
      case Chosen:
        if (result != ZPF_PLAN_OK)
          return {};
        if (!*format) {
          if (!text)
            throw int64_t(ZPFM_ERR_INVALID_ARG);
          archive = text;
        }
        at = Asked;
        if (!*format && hidden > 0) {
          zpf::PlanStep s =
              step(ZPF_PLAN_QUESTION, ZPF_PLAN_ASK_YES_NO_CANCEL, panel, ZPF_ADD_PLAN_DELETING, "");
          s.title = t(ZPF_TEXT("Add to Archive"));
          s.text = worded([&](char *out, int64_t capacity) {
            return zpf_tree_question_text(hidden, t.lookup, t.user, out, capacity);
          });
          return s;
        }
        result = ZPF_PLAN_YES;
        continue;
      case Asked:
        // No acts on the shown items; with none shown, on none, as Cancel.
        if (result == ZPF_PLAN_CANCEL || (result == ZPF_PLAN_NO && shown == 0) || result < 0)
          return {};
        onlyShown = result == ZPF_PLAN_NO;
        if (!email) {
          at = Ran;
          return run();
        }
        return attach(t);
      case Attached:
        if (result >= 0 && !text)
          throw int64_t(ZPFM_ERR_INVALID_ARG);
        if (result < 0) {
          // Nothing ran: nothing is listed again.
          at = Done;
          return say(t, worded([&](char *out, int64_t capacity) {
                       return zpf_frontend_text(ZPF_FRONTEND_TEXT_ATTACHMENT_FOLDER, text, nullptr, t.lookup,
                                                t.user, out, capacity);
                     }));
        }
        attachment = text;
        archive = joined(attachment, mailName);
        at = Ran;
        return run();
      case Ran: {
        if (!email)
          return list();
        // A made archive is mailed; one the run's hook handed out already is
        // the frontend's to report.
        const bool made = result == ZPFM_OK || result == ZPF_ARCHIVE_CREATED_WITH_OMISSIONS ||
                          result == ZPF_ARCHIVE_CREATED_SOURCES_RETAINED;
        at = Mailed;
        return step(ZPF_PLAN_RUN, ZPF_ADD_PLAN_MAIL, panel, made ? ZPF_ADD_PLAN_MADE : 0, archive);
      }
      case Mailed:
        handedOut = result == ZPFM_OK;
        at = Said;
        if (text && *text)
          return say(t, text);
        continue;
      case Said:
        if (handedOut)
          return list();
        at = Discarded;
        return step(ZPF_PLAN_RUN, ZPF_ADD_PLAN_DISCARD, panel, 0, attachment);
      case Discarded:
        at = Listed;
        if (result < 0)
          return say(t, worded([&](char *out, int64_t capacity) {
                       return zpf_frontend_text(ZPF_FRONTEND_TEXT_REMOVE_FOLDER, text ? text : "", nullptr,
                                                t.lookup, t.user, out, capacity);
                     }));
        continue;
      case Listed:
        return list();
      default:
        return {};
      }
  }

private:
  enum At {
    Start,
    Chosen,
    Asked,
    Attached,
    Ran,
    Mailed,
    Said,
    Discarded,
    Listed,
    Done
  };
  zpf::PlanStep say(const zpf::Text &t, std::string text) const {
    zpf::PlanStep s = step(ZPF_PLAN_QUESTION, ZPF_PLAN_ASK_OK, panel, 0, "");
    s.title = t(ZPF_TEXT("Add to Archive"));
    s.text = std::move(text);
    return s;
  }
  zpf::PlanStep chooser(const zpf::Text &t) const {
    const int64_t flags = (single == 1 ? ZPF_ADD_PLAN_SINGLE : 0) | (email ? ZPF_ADD_PLAN_EMAIL : 0);
    if (*format) {
      zpf::PlanStep s = step(ZPF_PLAN_DIALOG, ZPF_ADD_PLAN_DEFAULTS, panel, flags, folder, leafOf(archive));
      s.text = format;
      return s;
    }
    zpf::PlanStep s = step(ZPF_PLAN_DIALOG, ZPF_ADD_PLAN_DIALOG, panel, flags, archive, leaf);
    s.title = t(ZPF_TEXT("Add to Archive"));
    s.text = source;
    return s;
  }
  // Compress and email: the archive is made in the attachment's folder under
  // the typed name, whatever folder was typed (Update.cpp).
  zpf::PlanStep attach(const zpf::Text &t) {
    mailName = leafOf(archive);
    if (mailName.empty() || mailName == "." || mailName == "..") {
      at = Done;
      return say(t, worded([&](char *out, int64_t capacity) {
                   return zpf_compress_check_text(nullptr, nullptr, ZPF_COMPRESS_CHECK_PATH, 1, t.lookup,
                                                  t.user, out, capacity);
                 }));
    }
#ifdef __linux__
    // The name xdg-email can hand on to the mail program.
    mailName = named([&](char *out, int64_t capacity) {
      const int64_t size = zpf_mail_attachment_name(mailName.c_str(), out, capacity);
      return size > 0 ? size - 1 : size;
    });
#endif
    at = Attached;
    return step(ZPF_PLAN_RUN, ZPF_ADD_PLAN_ATTACH, panel, 0, "", mailName);
  }
  zpf::PlanStep run() const {
    return step(ZPF_PLAN_RUN, ZPF_ADD_PLAN_RUN, panel,
                (onlyShown ? ZPF_ADD_PLAN_SHOWN : 0) | (email ? ZPF_ADD_PLAN_MAIL_FIRST : 0), archive,
                source);
  }
  zpf::PlanStep list() {
    at = Done;
    return step(ZPF_PLAN_LIST, 0, panel, 0, "");
  }
  const int64_t panel;
  const char *const format;
  const bool email;
  std::string source, folder, archive, leaf, failure, attachment, mailName;
  int64_t single = 0, hidden = 0, shown = 0;
  bool empty = true, onlyShown = false, handedOut = false;
  At at = Start;
};

// An item's name as the panel shows it: in an archive's view as upstream
// shows an archive's names (zpf_archive_name), else as it is.
std::string shownName(const std::string &name, bool view) {
  return view ? named([&](char *out, int64_t capacity) {
    return zpf_archive_name(name.c_str(), ZPF_ARCHIVE_NAME_SHOWN, out, capacity);
  })
              : name;
}
std::string lines(const std::vector<std::string> &names, bool view) {
  std::string out;
  for (const auto &name : names)
    out += (out.empty() ? "" : "\n") + shownName(name, view);
  return out;
}
// Tree view's question (zpf_tree_question_text), for the hidden items.
zpf::PlanStep treeQuestion(int64_t panel, int64_t flags, int64_t hidden, std::string title,
                           const zpf::Text &t) {
  zpf::PlanStep s = step(ZPF_PLAN_QUESTION, ZPF_PLAN_ASK_YES_NO_CANCEL, panel, flags, "");
  s.title = std::move(title);
  s.text = worded([&](char *out, int64_t capacity) {
    return zpf_tree_question_text(hidden, t.lookup, t.user, out, capacity);
  });
  return s;
}
zpf::PlanStep message(int64_t panel, std::string title, std::string text) {
  zpf::PlanStep s = step(ZPF_PLAN_QUESTION, ZPF_PLAN_ASK_OK, panel, 0, "");
  s.title = std::move(title);
  s.text = std::move(text);
  return s;
}
// Upstream's CheckBeforeUpdate, as the gate decides symbol for folder: true
// when the command is refused, why its words ("" where it says nothing).
bool refusedBy(const char *symbol, ZpfmFolder *folder, const zpf::Text &t, std::string &why) {
  int64_t reason = 0, detail = 0;
  if (const int64_t r = zpf_command_gate(symbol, folder, ZPFM_CMD_WIRED, &reason, &detail))
    throw r;
  if (reason)
    why = worded([&](char *out, int64_t capacity) {
      return zpf_command_refusal_text(symbol, reason, detail, t.lookup, t.user, out, capacity);
    });
  return reason != 0;
}
// The refusal said, titled "7zpfm" as a refused key's, or nothing.
zpf::PlanStep refusalStep(int64_t panel, const std::string &why) {
  return why.empty() ? zpf::PlanStep() : message(panel, "7zpfm", why);
}

// Copy To and Move To, and Copy and Move to Same (same), as upstream's
// CApp::OnCopy (App.cpp): the items, the dialog's offer and information, the
// move-out question, the run, and what is listed again.
class TransferPlan final : public zpf::Planner {
public:
  TransferPlan(const ZpfPlanInput &input, bool move, bool same, const zpf::Text &t)
      : panel(input.panel), move(move), same(same), two(input.other != nullptr),
        title(t(move ? ZPF_TEXT("Move") : ZPF_TEXT("Copy"))), source(input.folder, -1, input.argument) {
    // The other panel by the path it shows, as upstream offers its folder
    // prefix: an archive inside an archive by the archives that hold it,
    // never its level's private copy, which only the level changes.
    if (two)
      other = input.other->OpenIdentity ? zpf::shown_path(*input.other->OpenIdentity)
                                        : Panel(input.other, -1).path;
    if (same) {
      // OnCopy's copyToSame: the focused item, in a folder on disk.
      int64_t focus = -1;
      if (const int64_t r = zpfm_folder_sel_focus(input.folder, &focus))
        throw r;
      if (focus < 0)
        return;
      if (!source.disk) {
        refusal = worded([&](char *out, int64_t capacity) {
          return zpf_transfer_refusal_text(ZPF_TARGET_UNSUPPORTED, move, "", ZPFM_OK, t.lookup, t.user, out,
                                           capacity);
        });
        return;
      }
      ZpfmProp p{};
      std::string text(256, '\0');
      if (const int64_t r = zpf_item_prop(input.folder, focus, ZPFM_ITEM_PROP_NAME, &p, text);
          r != ZPFM_OK || p.kind != ZPFM_KIND_STR)
        throw r ? r : int64_t(ZPFM_ERR_INTERNAL);
      all.names = {p.v.str};
      all.indices = {focus};
    } else {
      // Get_ItemIndices_OperSmart: every item when none is selected; Move To
      // in Tree view asks about items hidden in collapsed folders.
      const Panel smart(input.folder, ZPFM_SEL_OPERATED_SMART, input.argument);
      all = {smart.names, smart.indices, {}};
      if (move)
        if (const int64_t r = zpf_tree_question(input.folder, "IDM_MOVE_TO", &hidden))
          throw r;
      if (hidden > 0) {
        const Panel shownItems(input.folder, ZPF_SEL_OPERATED_SHOWN, input.argument);
        shown = {shownItems.names, shownItems.indices, {}};
      }
    }
    for (Items *items : {&all, &shown})
      if (!items->names.empty())
        items->info = worded([&](char *out, int64_t capacity) {
          return zpf_transfer_info_text(input.folder, items->indices.data(), int64_t(items->indices.size()),
                                        source.path.c_str(), t.lookup, t.user, out, capacity);
        });
    if (all.names.empty())
      return;
    offer = worded([&](char *out, int64_t capacity) {
      return zpf_transfer_offer(source.path.c_str(), two ? other.c_str() : nullptr,
                                same ? all.names[0].c_str() : nullptr, out, capacity);
    });
    // A move out of an archive's view asks first, naming the archive that
    // changes by the identity it was opened with (the gate allows no move
    // from a view without one).
    if (move && source.view) {
      ZpfOperationIdentity *captured = nullptr;
      if (const int64_t r = zpf_operation_identity_capture(input.folder, &captured))
        throw r;
      identity.reset(captured);
    }
  }
  zpf::PlanStep next(int64_t result, const char *text, const zpf::Text &t) override {
    for (;;)
      switch (at) {
      case Start:
        at = Done;
        if (!refusal.empty())
          return message(panel, title, refusal);
        if (all.names.empty())
          return {};
        at = Asked;
        if (hidden > 0)
          return treeQuestion(panel, ZPF_TRANSFER_PLAN_HIDDEN, hidden, t(ZPF_TEXT("Move")), t);
        result = ZPF_PLAN_YES;
        continue;
      case Asked: {
        // No acts on the shown items; with none shown, on none, as Cancel.
        if (result == ZPF_PLAN_CANCEL || (result == ZPF_PLAN_NO && shown.names.empty()) || result < 0)
          return {};
        if (result == ZPF_PLAN_NO)
          all = shown;
        at = Chosen;
        zpf::PlanStep s = step(ZPF_PLAN_DIALOG, ZPF_TRANSFER_PLAN_DIALOG, panel,
                               (move ? ZPF_TRANSFER_PLAN_MOVE : 0) | (same ? ZPF_TRANSFER_PLAN_SAME : 0),
                               offer, two ? other : "");
        s.title = title;
        s.text = all.info;
        s.items = all.names;
        return s;
      }
      case Chosen: {
        if (result != ZPF_PLAN_OK)
          return {};
        if (!text)
          throw int64_t(ZPFM_ERR_INVALID_ARG);
        destination = text;
        at = Confirmed;
        const auto words = [&](int64_t part) {
          return worded([&](char *out, int64_t capacity) {
            return zpf_transfer_move_out_text(identity.get(), nullptr, move, int64_t(all.names.size()), part,
                                              t.lookup, t.user, out, capacity);
          });
        };
        if (move && source.view) {
          zpf::PlanStep s = step(ZPF_PLAN_QUESTION, ZPF_PLAN_ASK_YES_NO, panel, ZPF_TRANSFER_PLAN_MOVE_OUT,
                                 lines(all.names, true));
          s.text = words(1);
          if (!s.text.empty()) {
            s.title = words(0);
            return s;
          }
        }
        result = ZPF_PLAN_YES;
        continue;
      }
      case Confirmed: {
        if (result != ZPF_PLAN_YES)
          return {};
        at = Ran;
        zpf::PlanStep s =
            step(ZPF_PLAN_RUN, ZPF_TRANSFER_PLAN_RUN, panel, move ? ZPF_TRANSFER_PLAN_MOVE : 0, destination);
        s.items = all.names;
        return s;
      }
      case Ran:
        // As OnCopy, after any result: the source for a move or to Same (with
        // one panel it is the destination), the destination unless to Same,
        // and the source's marks unless to Same.
        at = Listed;
        if (move || same || !two)
          return step(ZPF_PLAN_LIST, 0, panel, 0, "");
        continue;
      case Listed:
        at = Cleared;
        if (two && !same)
          return step(ZPF_PLAN_LIST, 0, 1 - panel, 0, "");
        continue;
      case Cleared:
        at = Done;
        if (!same)
          return step(ZPF_PLAN_MARKS, 0, panel, 0, "");
        continue;
      default:
        return {};
      }
  }

private:
  struct Items {
    std::vector<std::string> names;
    std::vector<int64_t> indices;
    std::string info;
  };
  // Frees by a direct call: the throw check cannot prove a call through a
  // function pointer nounwind.
  struct IdentityFree {
    void operator()(ZpfOperationIdentity *p) const { zpf_operation_identity_free(p); }
  };
  enum At {
    Start,
    Asked,
    Chosen,
    Confirmed,
    Ran,
    Listed,
    Cleared,
    Done
  };
  const int64_t panel;
  const bool move, same, two;
  const std::string title;
  const Panel source;
  std::string other, offer, refusal, destination;
  Items all, shown;
  int64_t hidden = 0;
  std::unique_ptr<ZpfOperationIdentity, IdentityFree> identity;
  At at = Start;
};

// Delete and Shift+Delete, as upstream's DeleteItems (PanelOperations.cpp):
// a refusal said as its key says it, Tree view's question, the topmost items,
// the question with the list below it, the run, the panel listed again.
class DeletePlan final : public zpf::Planner {
public:
  DeletePlan(const ZpfPlanInput &input, bool permanent, const zpf::Text &t)
      : panel(input.panel), source(input.folder, -1, input.argument) {
    // CheckBeforeUpdate: why, or nothing as a disabled item says it.
    if ((refused = refusedBy("IDM_DELETE", input.folder, t, refusal)))
      return;
    if (!source.disk && !source.view)
      throw int64_t(ZPFM_ERR_INVALID_ARG);
    trash = source.disk && zpf_delete_uses_trash(permanent ? 1 : 0);
    if (const int64_t r = zpf_tree_question(input.folder, "IDM_DELETE", &hidden))
      throw r;
    read(input, ZPFM_SEL_OPERATED, all, t);
    if (hidden > 0)
      read(input, ZPF_SEL_OPERATED_SHOWN, shown, t);
  }
  zpf::PlanStep next(int64_t result, const char *, const zpf::Text &t) override {
    for (;;)
      switch (at) {
      case Start:
        at = Done;
        if (refused)
          return refusalStep(panel, refusal);
        at = Asked;
        if (hidden > 0)
          return treeQuestion(panel, ZPF_DELETE_PLAN_HIDDEN, hidden, t(ZPF_TEXT("Delete")), t);
        result = ZPF_PLAN_YES;
        continue;
      case Asked: {
        if (result == ZPF_PLAN_CANCEL || (result == ZPF_PLAN_NO && shown.names.empty()) || result < 0)
          return {};
        if (result == ZPF_PLAN_NO)
          all = shown;
        if (all.names.empty())
          return {};
        at = Confirmed;
        zpf::PlanStep s =
            step(ZPF_PLAN_QUESTION, ZPF_PLAN_ASK_YES_NO_CANCEL, panel,
                 ZPF_DELETE_PLAN_CONFIRM | (trash ? ZPF_DELETE_PLAN_YES : 0), all.list);
        s.title = all.title;
        s.text = all.text;
        s.items = all.names;
        return s;
      }
      case Confirmed: {
        if (result != ZPF_PLAN_YES)
          return {};
        at = Ran;
        zpf::PlanStep s = step(ZPF_PLAN_RUN,
                               source.view ? ZPF_DELETE_PLAN_ARCHIVE
                               : trash     ? ZPF_DELETE_PLAN_TRASH
                                           : ZPF_DELETE_PLAN_DELETE,
                               panel, 0, source.path);
        s.title = all.title;
        s.items = all.names;
        return s;
      }
      case Ran:
        // A cancelled archive change left the archive as it was.
        at = Done;
        if (source.view && result == ZPFM_ERR_ABORTED)
          return {};
        return step(ZPF_PLAN_LIST, 0, panel, 0, "");
      default:
        return {};
      }
  }

private:
  struct Items {
    std::vector<std::string> names;
    std::string title, text, list;
  };
  // The topmost of the items what selects (zpf_names_topmost), and the
  // question's words for them: one folder as the panel lists it. In an
  // archive's Flat View a folder row is its own entry, which goes without what
  // is in it, as upstream's: every item is taken, and one folder is asked about
  // as an item.
  void read(const ZpfPlanInput &input, int64_t what, Items &items, const zpf::Text &t) const {
    const Panel here(input.folder, what, input.argument);
    std::vector<const char *> list;
    for (const auto &name : here.names)
      list.push_back(name.c_str());
    const bool alone = source.view && input.folder->Flat && !input.folder->Tree;
    std::vector<int64_t> kept(list.size(), 1);
    if (!alone)
      if (const int64_t r = zpf_names_topmost(list.data(), int64_t(list.size()), kept.data()); r < 0)
        throw r;
    int64_t first = -1;
    for (size_t i = 0; i < kept.size(); ++i)
      if (kept[i]) {
        if (items.names.empty())
          first = here.indices[i];
        items.names.push_back(here.names[i]);
      }
    if (items.names.empty())
      return;
    int64_t folder = 0;
    if (items.names.size() == 1 && !alone) {
      ZpfmProp p{};
      std::string text;
      if (const int64_t r = zpf_item_prop(input.folder, first, ZPFM_ITEM_PROP_IS_FOLDER, &p, text))
        throw r;
      folder = p.kind == ZPFM_KIND_BOOL && p.v.i64 == ZPFM_TRUE ? 1 : 0;
    }
    const std::string name = shownName(items.names[0], source.view);
    const auto words = [&](int64_t part) {
      return worded([&](char *out, int64_t capacity) {
        return zpf_delete_question_text(trash ? 1 : 0, int64_t(items.names.size()), name.c_str(), folder,
                                        part, t.lookup, t.user, out, capacity);
      });
    };
    items.title = words(0);
    items.text = words(1);
    items.list = source.path + "\n\n" + lines(items.names, source.view);
  }
  enum At {
    Start,
    Asked,
    Confirmed,
    Ran,
    Done
  };
  const int64_t panel;
  const Panel source;
  bool refused = false, trash = false;
  std::string refusal;
  Items all, shown;
  int64_t hidden = 0;
  At at = Start;
};

// The name of the item at index in folder's listing.
std::string itemName(ZpfmFolder *folder, int64_t index) {
  ZpfmProp p{};
  std::string text(256, '\0');
  if (const int64_t r = zpf_item_prop(folder, index, ZPFM_ITEM_PROP_NAME, &p, text);
      r != ZPFM_OK || p.kind != ZPFM_KIND_STR)
    throw r ? r : int64_t(ZPFM_ERR_INTERNAL);
  return p.v.str;
}
// The item Rename and Comment act on, as upstream's GetFocusedItem: the
// focused one, or with none focused the one operated item (the gate's rule).
std::string focusedName(ZpfmFolder *folder) {
  int64_t focus = -1;
  if (const int64_t r = zpfm_folder_sel_focus(folder, &focus))
    throw r;
  if (focus >= 0)
    return itemName(folder, focus);
  const Panel operated(folder, ZPFM_SEL_OPERATED);
  if (operated.names.size() != 1)
    throw int64_t(ZPFM_ERR_INVALID_ARG);
  return operated.names[0];
}
// A failure in zpf_mutate_failure_text's words, as a box titled with them.
zpf::PlanStep mutateFailure(int64_t panel, int64_t operation, const std::string &name, int64_t result,
                            int64_t error, const zpf::Text &t) {
  const auto part = [&](int64_t which) {
    return worded([&](char *out, int64_t capacity) {
      return zpf_mutate_failure_text(operation, name.c_str(), result, error, which, t.lookup, t.user, out,
                                     capacity);
    });
  };
  return message(panel, part(0), part(1));
}

// Rename, Create Folder and Create File (operation: ZPFM_MUTATE_*), as
// upstream's RenameFile with OnEndLabelEdit, CreateFolder and CreateFile: the
// refusal said, the box's words and proposal, the name checked first in an
// archive, the run, the panel listed again with zpf_mutate_focus's item.
class NamePlan final : public zpf::Planner {
public:
  NamePlan(const ZpfPlanInput &input, int64_t operation, const zpf::Text &t)
      : panel(input.panel), operation(operation), source(input.folder, -1, input.argument) {
    const char *symbol = renaming()                               ? "IDM_RENAME"
                         : operation == ZPFM_MUTATE_CREATE_FOLDER ? "IDM_CREATE_FOLDER"
                                                                  : "IDM_CREATE_FILE";
    if ((refused = refusedBy(symbol, input.folder, t, refusal)))
      return;
    if (!source.disk && !source.view)
      throw int64_t(ZPFM_ERR_INVALID_ARG);
    if (renaming())
      original = focusedName(input.folder);
  }
  zpf::PlanStep next(int64_t result, const char *text, const zpf::Text &t) override {
    switch (at) {
    case Start: {
      at = Done;
      if (refused)
        return refusalStep(panel, refusal);
      at = Named;
      const bool folder = operation == ZPFM_MUTATE_CREATE_FOLDER;
      // Upstream's titles, captions and defaults (resource.rc IDS_RENAME,
      // IDS_CREATE_FOLDER_NAME, IDS_CREATE_FILE_NAME, IDS_CREATE_FOLDER_DEFAULT_NAME,
      // IDS_CREATE_FILE_DEFAULT_NAME); Rename's own box says Name.
      zpf::PlanStep s = step(ZPF_PLAN_DIALOG, ZPF_NAME_PLAN_DIALOG, panel, 0, source.path,
                             renaming() ? shownName(leafOf(original), source.view)
                             : folder   ? t(ZPF_TEXT("New Folder"))
                                        : t(ZPF_TEXT("New File")));
      s.title = t(renaming() ? ZPF_TEXT("Rename")
                  : folder   ? ZPF_TEXT("Create Folder")
                             : ZPF_TEXT("Create File"));
      s.text = t(renaming() ? ZPF_TEXT("Name:") : folder ? ZPF_TEXT("Folder name:") : ZPF_TEXT("File Name:"));
      return s;
    }
    case Named: {
      at = Done;
      if (result != ZPF_PLAN_OK)
        return {};
      value = text ? text : ""; // an empty name is refused by its run
      // In an archive the name is checked before anything runs, as upstream's
      // update checks it; a name with folders makes them, or moves the
      // renamed item into them.
      if (source.view) {
        const int64_t bad =
            zpf_name_check(value.data(), int64_t(value.size()), ZPF_NAME_ARCHIVE | ZPF_NAME_PATH);
        if (bad < 0)
          throw bad;
        if (bad)
          return mutateFailure(panel, operation, value, ZPFM_ERR_INVALID_ARG, 0, t);
      }
      at = Ran;
      zpf::PlanStep s = step(ZPF_PLAN_RUN, source.view ? ZPF_NAME_PLAN_ARCHIVE : ZPF_NAME_PLAN_RUN, panel,
                             operation, source.path, renaming() ? original : value);
      s.text = renaming() ? value : "";
      return s;
    }
    case Ran: {
      // As upstream's, listed again after a failure too (fixed in its 9.26),
      // not after a failed Create File; a cancelled archive change left the
      // archive as it was (DIVERGENCES.md).
      at = Done;
      const bool done = result == ZPFM_OK;
      if ((operation == ZPFM_MUTATE_CREATE_FILE && !done) || result == ZPFM_ERR_ABORTED)
        return {};
      // The item focused, named as the panel names its items.
      const std::string listed = source.view ? named([&](char *out, int64_t capacity) {
        return zpf_archive_name(value.c_str(), ZPF_ARCHIVE_NAME_ITEM, out, capacity);
      })
                                             : value;
      return step(ZPF_PLAN_LIST, 0, panel, done && !renaming() ? ZPF_PLAN_LIST_ALONE : 0, "",
                  named([&](char *out, int64_t capacity) {
                    return zpf_mutate_focus(operation, original.c_str(), listed.c_str(), done ? 1 : 0, out,
                                            capacity);
                  }));
    }
    default:
      return {};
    }
  }

private:
  bool renaming() const { return operation == ZPFM_MUTATE_RENAME; }
  enum At {
    Start,
    Named,
    Ran,
    Done
  };
  const int64_t panel, operation;
  const Panel source;
  bool refused = false;
  std::string refusal, original, value;
  At at = Start;
};

// Comment, as upstream's ChangeComment: the refusal said, the focused item's
// comment read (on disk now, from the folder's descript.ion; in an archive
// by a run that may ask a password), the box, the comment set, the panel
// listed again with its marks and focus.
class CommentPlan final : public zpf::Planner {
public:
  CommentPlan(const ZpfPlanInput &input, const zpf::Text &t)
      : panel(input.panel), source(input.folder, -1, input.argument) {
    if ((refused = refusedBy("IDM_COMMENT", input.folder, t, refusal)))
      return;
    if (!source.disk && !source.view)
      throw int64_t(ZPFM_ERR_INVALID_ARG);
    item = focusedName(input.folder);
    // Upstream's title: the item as the panel shows it, " : " and "Comment";
    // the name isolated from right-to-left words, which then take the
    // title's direction (zpf::filled).
    title = zpf::filled("%1 : " + t(ZPF_TEXT("Comment")), shownName(item, source.view));
    caption = t(ZPF_TEXT("&Comment:"));
    if (source.view)
      return;
    int64_t error = 0;
    const int64_t length = zpf_mutate_comment(source.path.c_str(), item.c_str(), nullptr, 0, &error);
    if (length >= 0) {
      comment.assign(size_t(length) + 1, '\0');
      const int64_t read =
          zpf_mutate_comment(source.path.c_str(), item.c_str(), &comment[0], length + 1, &error);
      if (read == length) {
        comment.resize(size_t(length));
        return;
      }
      failed = read < 0 ? read : int64_t(ZPFM_ERR_CHANGED);
    } else
      failed = length;
    if (failed == ZPFM_ERR_NO_MEM)
      throw failed;
    failure = mutateFailure(panel, ZPF_MUTATE_COMMENT, item, failed, error, t);
  }
  zpf::PlanStep next(int64_t result, const char *text, const zpf::Text &) override {
    switch (at) {
    case Start:
      at = Done;
      if (refused)
        return refusalStep(panel, refusal);
      if (failed)
        return failure;
      if (source.disk)
        return dialog();
      at = Read;
      return step(ZPF_PLAN_RUN, ZPF_COMMENT_PLAN_READ, panel, 0, source.path, item);
    case Read:
      at = Done;
      if (result != ZPFM_OK)
        return {};
      comment = text ? text : "";
      return dialog();
    case Asked: {
      at = Done;
      if (result != ZPF_PLAN_OK)
        return {};
      at = Ran;
      zpf::PlanStep s = step(ZPF_PLAN_RUN, source.view ? ZPF_COMMENT_PLAN_ARCHIVE : ZPF_COMMENT_PLAN_SET,
                             panel, 0, source.path, item);
      s.text = text ? text : ""; // an empty comment removes it
      return s;
    }
    case Ran:
      // As upstream's, listed again after a failure too, its marks and focus
      // as they were; a cancelled archive change left the archive as it was.
      at = Done;
      if (result == ZPFM_ERR_ABORTED)
        return {};
      return step(ZPF_PLAN_LIST, 0, panel, 0, "");
    default:
      return {};
    }
  }

private:
  // Upstream's ComboDialog (resource.rc IDS_COMMENT2's caption).
  zpf::PlanStep dialog() {
    at = Asked;
    zpf::PlanStep s = step(ZPF_PLAN_DIALOG, ZPF_COMMENT_PLAN_DIALOG, panel,
                           source.view ? ZPF_COMMENT_PLAN_CHECKED : 0, source.path, comment);
    s.title = title;
    s.text = caption;
    return s;
  }
  enum At {
    Start,
    Read,
    Asked,
    Ran,
    Done
  };
  const int64_t panel;
  const Panel source;
  bool refused = false;
  int64_t failed = ZPFM_OK;
  std::string refusal, item, title, caption, comment;
  zpf::PlanStep failure;
  At at = Start;
};

// Link's three rules, as upstream's LinkDialog.cpp: an empty "Link from" does
// nothing; a link not made is said in a box over the dialog, which stays
// open; the panel is listed again once a link is made. Out of memory making
// it ends 7zpfm (fatal_exit.hpp): Link is its dialog's action, not an
// operation, and neither the box nor the dialog is given again.
class LinkPlan final : public zpf::Planner {
public:
  LinkPlan(const ZpfPlanInput &input, const zpf::Text &t)
      : panel(input.panel), source(input.folder, ZPFM_SEL_OPERATED, input.argument) {
    if ((refused = refusedBy("IDM_LINK", input.folder, t, refusal)))
      return;
    if (!source.disk || source.names.size() != 1)
      throw int64_t(ZPFM_ERR_INVALID_ARG);
    item = joined(source.path, source.names[0]);
    // The other panel's folder on disk, as 7zFM's Link proposes it.
    if (input.other)
      if (const Panel there(input.other, -1); there.disk)
        other = there.path;
    title = t(ZPF_TEXT("Link"));
  }
  zpf::PlanStep next(int64_t result, const char *text, const zpf::Text &t) override {
    switch (at) {
    case Start:
      at = Done;
      return refused ? refusalStep(panel, refusal) : dialog();
    case Asked:
      at = Done;
      if (result != ZPF_PLAN_OK)
        return {};
      if (!text || !*text)
        return dialog();
      at = Ran;
      return step(ZPF_PLAN_RUN, ZPF_LINK_PLAN_RUN, panel, 0, source.path, text);
    case Ran: {
      at = Done;
      if (result == ZPFM_OK)
        return step(ZPF_PLAN_LIST, 0, panel, 0, "");
      if (result == ZPFM_ERR_NO_MEM)
        zpf::out_of_memory_exit();
      at = Said;
      return message(panel, worded([&](char *out, int64_t capacity) {
                       return zpf_frontend_text(ZPF_FRONTEND_TEXT_APP_TITLE, nullptr, nullptr, t.lookup,
                                                t.user, out, capacity);
                     }),
                     worded([&](char *out, int64_t capacity) {
                       return zpf_link_failure_text(result, t.lookup, t.user, out, capacity);
                     }));
    }
    case Said:
      return dialog();
    default:
      return {};
    }
  }

private:
  zpf::PlanStep dialog() {
    at = Asked;
    zpf::PlanStep s = step(ZPF_PLAN_DIALOG, ZPF_LINK_PLAN_DIALOG, panel, 0, source.path, item);
    s.title = title;
    s.text = other;
    return s;
  }
  enum At {
    Start,
    Asked,
    Ran,
    Said,
    Done
  };
  const int64_t panel;
  const Panel source;
  bool refused = false;
  std::string refusal, item, other, title;
  At at = Start;
};

// Split File and Combine Files, as upstream's CApp::Split and CApp::Combine
// with SplitDialog's OnOK (PanelSplitFile.cpp, SplitDialog.cpp): a folder
// they cannot run in said, then several items or a folder, nothing operated
// nothing; Combine's
// parts checked before its dialog, the folder proposed, an incorrect size
// said over the dialog, which stays open; once it has closed the file checked
// again, 100 volumes or more confirmed and then 2^29 or more refused, the
// folder typed taken against the one proposed and made, an existing combined
// file refused, the run, the panel listed again.
class PartsPlan final : public zpf::Planner {
public:
  PartsPlan(const ZpfPlanInput &input, bool split, const zpf::Text &t)
      : panel(input.panel), split(split), here(input.folder, ZPFM_SEL_OPERATED, input.argument) {
    // The folder first, as upstream's: Split runs on disk or in Volumes, its
    // drive list (Is_IO_FS_Folder; 7zpfm has no alternate streams folder),
    // Combine on disk alone (IsFSFolder); elsewhere, an archive's view
    // among them, IDS_OPERATION_IS_NOT_SUPPORTED.
    if ((refused = !here.disk && !(split && here.volumes))) {
      refusal = t(ZPF_TEXT("Operation is not supported."));
      return;
    }
    if ((refused = refusedBy(split ? "IDM_SPLIT" : "IDM_COMBINE", input.folder, t, refusal))) {
      // The gate refuses anything but one file on disk (upstream's
      // isOneFsFile), saying nothing: items said as upstream's
      // IDS_SELECT_ONE_FILE and IDS_COMBINE_SELECT_ONE_FILE, a volume
      // being a folder.
      if (!here.names.empty())
        refusal = t(split ? ZPF_TEXT("You must select one file")
                          : ZPF_TEXT("Select only first part of split file"));
      return;
    }
    if (!here.disk || here.names.size() != 1)
      throw int64_t(ZPFM_ERR_INVALID_ARG);
    source = joined(here.path, here.names[0]);
    // As upstream's: the other panel's folder on disk, or the file's own,
    // with its '/'.
    proposal = folderOf(source);
    if (input.other)
      if (const Panel there(input.other, -1); there.disk)
        proposal = there.path;
    if (proposal.empty() || proposal.back() != '/')
      proposal += '/';
    title =
        words(t, split ? ZPF_PARTS_TEXT_SPLIT_TITLE : ZPF_PARTS_TEXT_COMBINE_TITLE, here.names[0].c_str());
  }
  zpf::PlanStep next(int64_t result, const char *text, const zpf::Text &t) override {
    switch (at) {
    case Start:
      at = Done;
      if (refused)
        return refusal.empty() ? zpf::PlanStep() : box(t, refusal);
      if (!split) {
        if (const int64_t reason = check(nullptr))
          return said(reason, t);
        info = words(t, ZPF_PARTS_TEXT_INFO, source.c_str());
      }
      return dialog();
    case Asked:
      at = Done;
      if (result != ZPF_PLAN_OK)
        return {};
      typed = text ? text : "";
      if (!split)
        return closed(nullptr, t);
      at = Sizing;
      return step(ZPF_PLAN_DIALOG, ZPF_PARTS_PLAN_SIZES, panel, ZPF_PARTS_PLAN_SPLIT, "");
    case Sizing:
      at = Done;
      if (result != ZPF_PLAN_OK)
        return {};
      // As upstream's OnOK: without the spaces, tabs and line ends around them.
      sizes = text ? text : "";
      sizes.erase(0, sizes.find_first_not_of(" \t\n"));
      sizes.erase(sizes.find_last_not_of(" \t\n") + 1);
      return closed(sizes.c_str(), t);
    case Over:
      return dialog();
    case Asking:
      at = Done;
      if (result != ZPF_PLAN_YES)
        return {};
      // As upstream's, once Yes is given: 2^29 volumes or more refused.
      if (uint64_t(count) >= zpf::kTooManyVolumes)
        return box(t, t(ZPF_TEXT("too big number of parts")));
      return made(t);
    case Ran:
      at = Done;
      return step(ZPF_PLAN_LIST, 0, panel, 0, "");
    default:
      return {};
    }
  }

private:
  zpf::PlanStep dialog() {
    at = Asked;
    zpf::PlanStep s = step(ZPF_PLAN_DIALOG, ZPF_PARTS_PLAN_DIALOG, panel, split ? ZPF_PARTS_PLAN_SPLIT : 0,
                           proposal, source);
    s.title = title;
    s.text = info;
    return s;
  }
  // The file's check (zpf_file_parts_check), with Split's sizes, and with
  // folder Combine's output; out of memory ends the plan.
  int64_t check(const char *volumeSizes, const char *folder = nullptr) {
    int64_t total = 0;
    const int64_t reason = zpf_file_parts_check(source.c_str(), volumeSizes, folder, &count, &total);
    if (reason == ZPFM_ERR_NO_MEM)
      throw reason;
    return reason;
  }
  std::string words(const zpf::Text &t, int64_t what, const char *file, const char *folder = nullptr,
                    int64_t value = 0) const {
    return worded([&](char *out, int64_t capacity) {
      return zpf_file_parts_text(what, file, folder, value, t.lookup, t.user, out, capacity);
    });
  }
  // A box titled "7-Zip", as upstream's MessageBox_Error, with text.
  zpf::PlanStep box(const zpf::Text &t, const std::string &text) const {
    return message(panel, worded([&](char *out, int64_t capacity) {
                     return zpf_frontend_text(ZPF_FRONTEND_TEXT_APP_TITLE, nullptr, nullptr, t.lookup, t.user,
                                              out, capacity);
                   }),
                   text);
  }
  // That box with what's words.
  zpf::PlanStep said(int64_t what, const zpf::Text &t, int64_t value = 0) const {
    return box(t, words(t, what, source.c_str(), destination.empty() ? nullptr : destination.c_str(), value));
  }
  // Once the dialog's OK is given: the file checked, an incorrect size said
  // over the dialog, which stays open; then 100 volumes or more asked.
  zpf::PlanStep closed(const char *volumeSizes, const zpf::Text &t) {
    const int64_t reason = check(volumeSizes);
    if (reason == ZPF_PARTS_SIZE_INCORRECT) {
      at = Over;
      zpf::PlanStep s = said(reason, t);
      s.flags = ZPF_PARTS_PLAN_OVER;
      return s;
    }
    if (reason)
      return said(reason, t);
    if (split && count >= 100) {
      at = Asking;
      zpf::PlanStep s = step(ZPF_PLAN_QUESTION, ZPF_PLAN_ASK_YES_NO_CANCEL, panel, 0, "");
      s.title = t(ZPF_TEXT("Confirm Splitting"));
      s.text = words(t, ZPF_PARTS_TEXT_CONFIRM, nullptr, nullptr, count);
      return s;
    }
    return made(t);
  }
  // The folder typed, taken against the one proposed and made, as upstream's
  // CreateComplexDir; Combine's output already there refused; then the run.
  zpf::PlanStep made(const zpf::Text &t) {
    destination = worded([&](char *out, int64_t capacity) {
      return zpf_navigation_absolute(proposal.c_str(), typed.empty() ? "." : typed.c_str(), out, capacity);
    });
    if (const int64_t r = zpf_transfer_target_make(ZPF_TARGET_FOLDER, destination.c_str())) {
      if (r == ZPFM_ERR_NO_MEM)
        throw r;
      return said(ZPF_PARTS_TEXT_FOLDER, t, r);
    }
    if (!split && check(nullptr, destination.c_str()) == ZPF_PARTS_OUTPUT_EXISTS)
      return said(ZPF_PARTS_OUTPUT_EXISTS, t);
    at = Ran;
    zpf::PlanStep s =
        step(ZPF_PLAN_RUN, ZPF_PARTS_PLAN_RUN, panel, split ? ZPF_PARTS_PLAN_SPLIT : 0, destination, source);
    s.text = sizes;
    if (split)
      s.title = leafOf(source);
    return s;
  }
  enum At {
    Start,
    Asked,
    Sizing,
    Over,
    Asking,
    Ran,
    Done
  };
  const int64_t panel;
  const bool split;
  const Panel here;
  bool refused = false;
  int64_t count = 0;
  std::string refusal, source, proposal, title, info, typed, sizes, destination;
  At at = Start;
};

// The topmost of names (zpf_names_topmost): a folder and items below it give
// the folder alone.
std::vector<std::string> topmost(const std::vector<std::string> &names) {
  std::vector<const char *> list;
  for (const auto &name : names)
    list.push_back(name.c_str());
  std::vector<int64_t> kept(list.size(), 1);
  if (const int64_t r = zpf_names_topmost(list.data(), int64_t(list.size()), kept.data()); r < 0)
    throw r;
  std::vector<std::string> out;
  for (size_t i = 0; i < kept.size(); ++i)
    if (kept[i])
      out.push_back(names[i]);
  return out;
}
// Why paths fail the core's check of pasted or copied files
// (zpf_transfer_sources_check), "" when they pass.
std::string sourcesRefusal(const std::vector<std::string> &paths, const zpf::Text &t) {
  std::vector<const char *> list;
  for (const auto &path : paths)
    list.push_back(path.c_str());
  int64_t index = -1, error = 0;
  const int64_t reason = zpf_transfer_sources_check(list.data(), int64_t(list.size()), &index, &error);
  if (reason < 0)
    throw reason;
  if (reason == ZPF_SOURCES_OK)
    return {};
  const char *path = index >= 0 && index < int64_t(list.size()) ? list[size_t(index)] : "";
  return worded([&](char *out, int64_t capacity) {
    return zpf_transfer_sources_text(reason, path, error, t.lookup, t.user, out, capacity);
  });
}
std::string sourceChanged(const zpf::Text &t) {
  return zpf::frontend_text(ZPF_FRONTEND_TEXT_SOURCE_CHANGED, nullptr, nullptr, t);
}

// Copy and Cut of files (cut), 7zpfm's own: Tree view's question for Cut,
// the topmost items, an archive's items exported to the scratch store, and
// the clipboard written unless another program replaced it meanwhile, the
// export discarded then.
class ClipboardPlan final : public zpf::Planner {
public:
  ClipboardPlan(const ZpfPlanInput &input, bool cut, const zpf::Text &t)
      : panel(input.panel), cut(cut), title(t(ZPF_TEXT("File clipboard"))),
        source(input.folder, -1, input.argument) {
    if (!source.disk && !source.view)
      throw int64_t(ZPFM_ERR_INVALID_ARG);
    if (cut)
      if (const int64_t r = zpf_tree_question(input.folder, "IDM_EDIT_CUT", &hidden))
        throw r;
    all = topmost(Panel(input.folder, ZPFM_SEL_OPERATED, input.argument).names);
    if (hidden > 0)
      shown = topmost(Panel(input.folder, ZPF_SEL_OPERATED_SHOWN, input.argument).names);
    // An archive changed since its view opened has no identity to capture.
    if (source.view) {
      ZpfOperationIdentity *captured = nullptr;
      const int64_t r = zpf_operation_identity_capture(input.folder, &captured);
      if (r != ZPFM_OK && r != ZPFM_ERR_CHANGED)
        throw r;
      identity.reset(captured);
      stale = r == ZPFM_ERR_CHANGED;
    }
  }
  zpf::PlanStep next(int64_t result, const char *text, const zpf::Text &t) override {
    for (;;)
      switch (at) {
      case Start:
        at = Asked;
        if (stale) {
          at = Done;
          return message(panel, title, sourceChanged(t));
        }
        if (hidden > 0)
          return treeQuestion(panel, ZPF_CLIPBOARD_PLAN_HIDDEN, hidden, title, t);
        result = ZPF_PLAN_YES;
        continue;
      case Asked: {
        at = Done;
        if (result == ZPF_PLAN_CANCEL || (result == ZPF_PLAN_NO && shown.empty()) || result < 0)
          return {};
        if (result == ZPF_PLAN_NO)
          all = shown;
        if (all.empty())
          return {};
        if (!current())
          return message(panel, title, sourceChanged(t));
        // Each item alone: a Flat View's items of one name in two folders
        // are asked about when they meet.
        if (source.disk) {
          for (const auto &name : all)
            if (const std::string why = sourcesRefusal({joined(source.path, name)}, t); !why.empty())
              return message(panel, title, why);
          at = Published;
          return publish();
        }
        at = Staged;
        return step(ZPF_PLAN_RUN, ZPF_CLIPBOARD_PLAN_STAGE, panel, 0, "");
      }
      case Staged:
        if (result >= 0 && !text)
          throw int64_t(ZPFM_ERR_INVALID_ARG);
        if (result < 0) {
          at = Done;
          return message(panel, zpf::frontend_text(ZPF_FRONTEND_TEXT_APP_TITLE, nullptr, nullptr, t),
                         t(ZPF_TEXT("Can't create temp folder")) +
                             (text && *text ? "\n" + std::string(text) : ""));
        }
        exported = text;
        at = Exported;
        {
          zpf::PlanStep s = step(ZPF_PLAN_RUN, ZPF_CLIPBOARD_PLAN_EXPORT, panel, 0, source.path, exported);
          s.items = all;
          return s;
        }
      case Exported:
        // The export's window has listed a failure; a cancel says nothing.
        // Out of memory checking the view, or making the step after, ends
        // the plan with it once the export is removed.
        at = Said;
        if (result != ZPFM_OK)
          continue;
        try {
          if (!current())
            return message(panel, title, sourceChanged(t));
          at = Published;
          return publish();
        } catch (...) {
          ended = zpf::abi_exception();
          at = Said;
          continue;
        }
      case Published:
        at = Said;
        if (result == ZPFM_OK) {
          at = Done;
          return {};
        }
        if (result == ZPF_CLIPBOARD_PLAN_REPLACED)
          return message(panel, title, worded([&](char *out, int64_t capacity) {
                           return zpf_clipboard_changed_text(t.lookup, t.user, out, capacity);
                         }));
        return message(panel, title, text && *text ? std::string(text) : resultWords(result, t));
      case Said:
        at = Done;
        if (exported.empty())
          return {};
        at = Discarded;
        return step(ZPF_PLAN_RUN, ZPF_CLIPBOARD_PLAN_DISCARD, panel, 0, exported);
      case Discarded:
        at = Ending;
        if (result < 0)
          return message(panel, title,
                         zpf::frontend_text(ZPF_FRONTEND_TEXT_REMOVE_FOLDER, text ? text : "", nullptr, t));
        continue;
      case Ending:
        at = Done;
        if (ended != ZPFM_OK)
          throw ended;
        return {};
      default:
        return {};
      }
  }

private:
  // A Cut is used once, by the frontend's Paste; an archive's items need the
  // archive as its view opened it. Out of memory checking it ends the plan:
  // it is never taken for a change.
  bool current() const {
    if (stale || !identity)
      return !stale;
    const int64_t now = zpf_operation_identity_check(identity.get());
    if (now == ZPFM_ERR_NO_MEM)
      throw now;
    return now == ZPFM_OK;
  }
  zpf::PlanStep publish() const {
    zpf::PlanStep s =
        step(ZPF_PLAN_RUN, ZPF_CLIPBOARD_PLAN_PUBLISH, panel,
             (cut ? ZPF_CLIPBOARD_PLAN_CUT : 0) | (cut && source.disk ? ZPF_CLIPBOARD_PLAN_MOVE : 0),
             source.path, exported);
    s.items = all;
    if (!cut)
      for (const auto &name : all)
        s.text += (s.text.empty() ? "" : "\n") + shownName(leafOf(name), source.view);
    return s;
  }
  static std::string resultWords(int64_t result, const zpf::Text &t) {
    return worded([&](char *out, int64_t capacity) {
      return zpf_result_text(result, t.lookup, t.user, out, capacity);
    });
  }
  struct IdentityFree {
    void operator()(ZpfOperationIdentity *p) const { zpf_operation_identity_free(p); }
  };
  enum At {
    Start,
    Asked,
    Staged,
    Exported,
    Published,
    Said,
    Discarded,
    Ending,
    Done
  };
  const int64_t panel;
  const bool cut;
  const std::string title;
  const Panel source;
  std::vector<std::string> all, shown;
  std::string exported;
  int64_t hidden = 0;
  int64_t ended = ZPFM_OK; // the failure the plan ends with once the export is removed
  bool stale = false;
  std::unique_ptr<ZpfOperationIdentity, IdentityFree> identity;
  At at = Start;
};

// Paste of files, 7zpfm's own: another program's files checked, this
// process's own Copy or Cut run from its source, checked before and after
// the move-out question, the panel listed again, and after a complete move
// the clipboard cleared, never a newer one.
class PastePlan final : public zpf::Planner {
public:
  PastePlan(const ZpfPlanInput &input, const zpf::Text &t)
      : panel(input.panel), flags(input.flags & (ZPF_PASTE_PLAN_OWN | ZPF_PASTE_PLAN_MOVE)),
        title(t(ZPF_TEXT("File clipboard"))), destination(input.folder, -1, input.argument) {
    if ((!destination.disk && !destination.view) || !input.items || input.count < 1)
      throw int64_t(ZPFM_ERR_INVALID_ARG);
    for (int64_t i = 0; i < input.count; ++i) {
      if (!input.items[i])
        throw int64_t(ZPFM_ERR_INVALID_ARG);
      items.push_back(input.items[i]);
    }
  }
  zpf::PlanStep next(int64_t result, const char *text, const zpf::Text &t) override {
    for (;;)
      switch (at) {
      case Start:
        if (flags & ZPF_PASTE_PLAN_OWN) {
          at = Checked;
          return step(ZPF_PLAN_RUN, ZPF_PASTE_PLAN_SOURCE, panel, 0, "");
        }
        if (const std::string why = sourcesRefusal(items, t); !why.empty()) {
          at = Done;
          return message(panel, title, why);
        }
        return run();
      case Checked:
        if (result == ZPFM_ERR_CHANGED) {
          at = Done;
          return message(panel, title, sourceChanged(t));
        }
        if (result < 0)
          throw result;
        if ((flags & ZPF_PASTE_PLAN_MOVE) && !asked && text && *text) {
          asked = true;
          at = Asked;
          const std::string archive = text;
          const auto words = [&](int64_t part) {
            return worded([&](char *out, int64_t capacity) {
              return zpf_transfer_move_out_text(nullptr, archive.c_str(), 1, int64_t(items.size()), part,
                                                t.lookup, t.user, out, capacity);
            });
          };
          zpf::PlanStep s = step(ZPF_PLAN_QUESTION, ZPF_PLAN_ASK_YES_NO, panel, ZPF_PASTE_PLAN_MOVE_OUT,
                                 lines(items, true));
          s.title = words(0);
          s.text = words(1);
          return s;
        }
        return run();
      case Asked:
        at = Done;
        if (result != ZPF_PLAN_YES)
          return {};
        at = Checked;
        return step(ZPF_PLAN_RUN, ZPF_PASTE_PLAN_SOURCE, panel, 0, "");
      case Ran:
        complete = result >= ZPFM_OK && result != ZPFM_COMPLETED_SOURCES_RETAINED;
        at = Listed;
        return step(ZPF_PLAN_LIST, 0, panel, 0, "");
      case Listed:
        at = Done;
        if ((flags & ZPF_PASTE_PLAN_MOVE) && complete)
          return step(ZPF_PLAN_RUN, ZPF_PASTE_PLAN_CLEAR, panel, 0, "");
        return {};
      default:
        return {};
      }
  }

private:
  zpf::PlanStep run() {
    at = Ran;
    zpf::PlanStep s = step(ZPF_PLAN_RUN, ZPF_PASTE_PLAN_RUN, panel, flags, destination.path);
    s.items = items;
    return s;
  }
  enum At {
    Start,
    Checked,
    Asked,
    Ran,
    Listed,
    Done
  };
  const int64_t panel, flags;
  const std::string title;
  const Panel destination;
  std::vector<std::string> items;
  bool asked = false, complete = false;
  At at = Start;
};

// A drop once zpf_transfer_drop has decided it, as upstream's
// CDropTarget::Drop goes on (PanelDrag.cpp): Add for the dropped files, this
// process's archive items exported for it first, then started apart from the
// drop; "Confirm File Copy" into an archive's view; this process's own drag
// checked, Tree view's question for a move, and run from its source; the
// drop taken, or refused, by what follows.
class DropPlan final : public zpf::Planner {
public:
  DropPlan(const ZpfPlanInput &input, const zpf::Text &t)
      : panel(input.panel), policy(input.result), own(input.flags & ZPF_DROP_PLAN_OWN),
        title(t(ZPF_TEXT("Drag files"))), target(input.folder, -1, input.argument ? input.argument : ""),
        source(own && input.other ? Panel(input.other, -1) : Panel()) {
    const int64_t known = ZPF_DROP_MOVE | ZPF_DROP_TO_ROW | ZPF_DROP_CONFIRM | ZPF_DROP_REFUSE | ZPF_DROP_ADD;
    if (!input.argument || policy < 0 || (policy & ~known) || (input.flags & ~ZPF_DROP_PLAN_OWN) ||
        !input.items || input.count < 1 || (own && !input.other) ||
        (own && source.view && (policy & ZPF_DROP_MOVE)))
      throw int64_t(ZPFM_ERR_INVALID_ARG);
    for (int64_t i = 0; i < input.count; ++i) {
      if (!input.items[i])
        throw int64_t(ZPFM_ERR_INVALID_ARG);
      items.push_back(input.items[i]);
    }
    chosen = items;
    // Tree view: a drag that moves asks about the hidden items it holds.
    if (own && source.disk && (policy & ZPF_DROP_MOVE)) {
      if (const int64_t r = zpf_tree_question(input.other, "ZPF_DROP_MOVE", &hidden))
        throw r;
      if (hidden > 0)
        shown = topmost(Panel(input.other, ZPF_SEL_OPERATED_SHOWN).names);
    }
  }
  zpf::PlanStep next(int64_t result, const char *text, const zpf::Text &t) override {
    for (;;)
      switch (at) {
      case Start:
        at = Done;
        if (policy & ZPF_DROP_REFUSE)
          return take(false);
        if (policy & ZPF_DROP_ADD) {
          at = Adding;
          if (own)
            return step(ZPF_PLAN_RUN, ZPF_DROP_PLAN_SOURCE, panel, 0, "");
          continue;
        }
        at = Confirmed;
        if (policy & ZPF_DROP_CONFIRM) {
          const auto words = [&](int64_t part) {
            return worded([&](char *out, int64_t capacity) {
              return zpf_transfer_drop_text(target.path.c_str(), part, t.lookup, t.user, out, capacity);
            });
          };
          zpf::PlanStep s = step(ZPF_PLAN_QUESTION, ZPF_PLAN_ASK_YES_NO_CANCEL, panel, 0, "");
          s.title = words(0);
          s.text = words(1);
          return s;
        }
        result = ZPF_PLAN_YES;
        continue;
      case Adding:
        at = Done;
        if (result == ZPFM_ERR_CHANGED)
          return message(panel, title, sourceChanged(t));
        if (result < 0)
          throw result;
        if (own && source.view) {
          at = Staged;
          return step(ZPF_PLAN_RUN, ZPF_DROP_PLAN_STAGE, panel, 0, "");
        }
        for (const auto &item : items)
          paths.push_back(own ? joined(source.path, item) : item);
        at = Taken;
        return take(false);
      case Staged:
        if (result >= 0 && !text)
          throw int64_t(ZPFM_ERR_INVALID_ARG);
        at = Done;
        if (result < 0)
          return message(panel, zpf::frontend_text(ZPF_FRONTEND_TEXT_APP_TITLE, nullptr, nullptr, t),
                         t(ZPF_TEXT("Can't create temp folder")) +
                             (text && *text ? "\n" + std::string(text) : ""));
        exported = text;
        at = Exported;
        {
          zpf::PlanStep s = step(ZPF_PLAN_RUN, ZPF_DROP_PLAN_EXPORT, panel, 0, source.path, exported);
          s.items = items;
          return s;
        }
      case Exported:
        // What the copy out made, a link as itself; nothing after a cancel,
        // or out of memory, which ends the drop (its window said so): the
        // export is removed. One that cannot be examined goes on to Add,
        // which says why. Out of memory examining one, the drop's own work
        // on what its export wrote (paths sized by the archive's names), ends
        // the drop too, as out of memory ends an operation (DIVERGENCES.md):
        // the export is removed, then the plan ends with it; so does a name
        // that cannot be made, with its failure.
        if (result != ZPFM_ERR_ABORTED && result != ZPFM_ERR_NO_MEM)
          try {
            for (const auto &item : items) {
              const std::string path =
                  joined(exported, named([&](char *out, int64_t capacity) {
                           return zpf_archive_name(item.c_str(), ZPF_ARCHIVE_NAME_WRITTEN, out, capacity);
                         }));
              const auto there = zpf::os::presence(path.c_str(), false);
              if (there.kind == zpf::os::Presence::Failed && there.error == ENOMEM)
                throw int64_t(ZPFM_ERR_NO_MEM);
              if (there.kind != zpf::os::Presence::Absent)
                paths.push_back(path);
            }
          } catch (...) {
            ended = zpf::abi_exception();
            paths.clear();
          }
        at = paths.empty() ? Discarded : Taken;
        if (paths.empty())
          return step(ZPF_PLAN_RUN, ZPF_DROP_PLAN_DISCARD, panel, 0, exported);
        return take(false);
      case Discarded:
        at = Ending;
        if (result < 0)
          return message(panel, title,
                         zpf::frontend_text(ZPF_FRONTEND_TEXT_REMOVE_FOLDER, text ? text : "", nullptr, t));
        continue;
      case Ending:
        at = Done;
        if (ended != ZPFM_OK)
          throw ended;
        return {};
      case Taken: {
        // The drop's folder on disk; none in an archive's view.
        at = Done;
        zpf::PlanStep s = step(ZPF_PLAN_RUN, ZPF_DROP_PLAN_ADD, panel,
                               own && source.disk ? ZPF_DROP_PLAN_OWN : 0, target.view ? "" : target.path);
        s.items = paths;
        return s;
      }
      case Confirmed:
        at = Done;
        if (result != ZPF_PLAN_YES)
          return {};
        if (!own)
          return run();
        at = Checked;
        return step(ZPF_PLAN_RUN, ZPF_DROP_PLAN_SOURCE, panel, 0, "");
      case Checked:
        at = Done;
        if (result == ZPFM_ERR_CHANGED)
          return message(panel, title, sourceChanged(t));
        if (result < 0)
          throw result;
        if (hidden > 0) {
          at = Asked;
          return treeQuestion(panel, ZPF_DROP_PLAN_HIDDEN, std::exchange(hidden, 0), title, t);
        }
        return run();
      case Asked:
        at = Done;
        if (result < 0 || result == ZPF_PLAN_CANCEL || (result == ZPF_PLAN_NO && shown.empty()))
          return {};
        if (result == ZPF_PLAN_NO)
          chosen = shown;
        at = Checked;
        return step(ZPF_PLAN_RUN, ZPF_DROP_PLAN_SOURCE, panel, 0, "");
      case Ran:
        complete = result >= ZPFM_OK && result != ZPFM_COMPLETED_SOURCES_RETAINED;
        at = Listed;
        return step(ZPF_PLAN_LIST, 0, panel, 0, "");
      case Listed:
        at = Done;
        if (complete)
          return take(policy & ZPF_DROP_MOVE);
        return {};
      default:
        return {};
      }
  }

private:
  zpf::PlanStep take(bool moved) const {
    return step(ZPF_PLAN_RUN, ZPF_DROP_PLAN_TAKE, panel, moved ? ZPF_DROP_PLAN_MOVED : 0, "");
  }
  zpf::PlanStep run() {
    at = Ran;
    zpf::PlanStep s =
        step(ZPF_PLAN_RUN, ZPF_DROP_PLAN_RUN, panel,
             (policy & ZPF_DROP_MOVE ? ZPF_DROP_PLAN_MOVE : 0) | (own ? ZPF_DROP_PLAN_OWN : 0), target.path);
    s.items = chosen;
    return s;
  }
  enum At {
    Start,
    Adding,
    Staged,
    Exported,
    Discarded,
    Ending,
    Taken,
    Confirmed,
    Checked,
    Asked,
    Ran,
    Listed,
    Done
  };
  const int64_t panel, policy;
  const bool own;
  const std::string title;
  const Panel target, source;
  std::vector<std::string> items, chosen, shown, paths;
  std::string exported;
  int64_t hidden = 0;
  int64_t ended = ZPFM_OK; // the failure the plan ends with once the export is removed
  bool complete = false;
  At at = Start;
};

// The end of this process's own drag, as upstream's after DoDragDrop
// (PanelDrag.cpp): the source's marks cleared after a drop that went through
// and listed nothing, KillSelection.
class DragEndPlan final : public zpf::Planner {
public:
  explicit DragEndPlan(const ZpfPlanInput &input) : panel(input.panel), flags(input.flags) {
    if (flags & ~(ZPF_DRAG_END_DROPPED | ZPF_DRAG_END_PENDING | ZPF_DRAG_END_CLEAN | ZPF_DRAG_END_LISTED |
                  ZPF_DRAG_END_SAME))
      throw int64_t(ZPFM_ERR_INVALID_ARG);
  }
  zpf::PlanStep next(int64_t, const char *, const zpf::Text &) override {
    const int64_t cleared = ZPF_DRAG_END_DROPPED | ZPF_DRAG_END_CLEAN | ZPF_DRAG_END_SAME;
    if (std::exchange(given, true) ||
        (flags & (cleared | ZPF_DRAG_END_PENDING | ZPF_DRAG_END_LISTED)) != cleared)
      return {};
    return step(ZPF_PLAN_MARKS, 0, panel, 0, "");
  }

private:
  const int64_t panel, flags;
  bool given = false;
};

// The external file once its program has ended, as upstream's
// OpenItemInArchive goes on (PanelItemOpen.cpp): the notice or none and its
// visibility saved, the copy read back, a view that cannot take it said
// first, upstream's question, the write-back, the panel listed again, and the
// copy removed, or kept where a step says so. Diff's form: each copy read
// back, changed ones asked about, nothing written back, and those read
// removed.
class ExternalPlan final : public zpf::Planner {
public:
  explicit ExternalPlan(const ZpfPlanInput &input)
      : panel(input.panel), folder(input.argument ? input.argument : ""),
        diff((input.flags & ZPF_EXTERNAL_PLAN_DIFF) != 0),
        unopened(!diff && (input.flags & ZPF_EXTERNAL_PLAN_UNOPENED) != 0),
        notice(unopened ? ZPF_EXTERNAL_NOTICE_NONE : zpf_external_notice(input.result)) {
    // Diff's copies, one or two; else the member and its copy.
    if (!input.items || (diff ? input.count < 1 || input.count > 2 : input.count != 2))
      throw int64_t(ZPFM_ERR_INVALID_ARG);
    for (int64_t i = 0; i < input.count; ++i)
      if (!input.items[i] || ((diff || i == 1) && !*input.items[i]))
        throw int64_t(ZPFM_ERR_INVALID_ARG);
    copies.assign(input.items + (diff ? 0 : 1), input.items + input.count);
    if (!diff)
      member = input.items[0];
    copy = copies[0];
  }
  zpf::PlanStep next(int64_t result, const char *text, const zpf::Text &t) override {
    switch (at) {
    case Start:
      if (unopened)
        return remove();
      if (notice == ZPF_EXTERNAL_NOTICE_NONE)
        return check(t);
      return noticeStep(t);
    case Noticed:
      finished = result == ZPF_PLAN_OK;
      // Its visibility is saved whatever is answered.
      if (text && notice == ZPF_EXTERNAL_NOTICE_SHOW && zpf_external_notice_hide() != ZPFM_OK) {
        at = Unsaved;
        return message(panel, title(t), words(ZPF_EXTERNAL_TEXT_SAVE_FAILED, t));
      }
      [[fallthrough]];
    case Unsaved:
      at = Done;
      return finished ? check(t) : zpf::PlanStep(); // Keep Recovery keeps the copy
    case Checked:
      if (diff)
        return diffChecked(result, t);
      // ZPF: upstream drops an edited member it cannot read. A copy that
      // could not be read is kept, its window said why, and nothing is asked.
      at = Done;
      if (result == ZPF_EXTERNAL_UNCHANGED || result == ZPF_EXTERNAL_GONE)
        return remove();
      if (result != ZPF_EXTERNAL_CHANGED)
        return {};
      at = Probed;
      return step(ZPF_PLAN_RUN, ZPF_EXTERNAL_PLAN_WRITABLE, panel, 0, copy, member);
    case Probed:
      at = Done;
      if (result < 0)
        return message(panel, words(ZPF_EXTERNAL_TEXT_TITLE, t), resultWords(result, t));
      if (result != ZPF_OPERATION_MUTATION_WRITABLE)
        // As upstream says a read-only folder, with why; the copy is kept.
        return message(panel, words(ZPF_EXTERNAL_TEXT_UPDATE_TITLE, t),
                       words(ZPF_EXTERNAL_TEXT_CANNOT_UPDATE, t, copy) + "\n" + t(ZPF_TEXT("Read-only")) +
                           "\n" + folder + "\n" + worded([&](char *out, int64_t capacity) {
                             return zpf_operation_mutation_reason_text(result, t.lookup, t.user, out,
                                                                       capacity);
                           }));
      {
        at = Asked;
        zpf::PlanStep s = step(ZPF_PLAN_QUESTION, ZPF_PLAN_ASK_YES_NO_CANCEL, panel, 0, "");
        s.title = words(ZPF_EXTERNAL_TEXT_UPDATE_TITLE, t);
        s.text = words(ZPF_EXTERNAL_TEXT_UPDATE_QUESTION, t, shownName(member, true));
        return s;
      }
    case Asked: {
      // Upstream's question: Yes updates, No and Cancel discard the copy.
      if (result != ZPF_PLAN_YES)
        return remove();
      at = Written;
      zpf::PlanStep s = step(ZPF_PLAN_RUN, ZPF_EXTERNAL_PLAN_WRITEBACK, panel, 0, copy, member);
      s.text = words(ZPF_EXTERNAL_TEXT_CANNOT_UPDATE, t, copy);
      return s;
    }
    case Written:
      // One not written back is kept; its window said why.
      at = Done;
      if (result != ZPFM_OK)
        return {};
      at = Listed;
      return step(ZPF_PLAN_LIST, 0, panel, 0, "");
    case Listed:
      return remove();
    case Modified:
      // Diff writes nothing back: Keep Recovery keeps every copy.
      at = Done;
      return result == ZPF_PLAN_OK ? remove() : zpf::PlanStep();
    case Removed:
      if (result != ZPFM_OK) {
        at = Said;
        return message(panel, title(t), text && *text ? std::string(text) : resultWords(result, t));
      }
      [[fallthrough]];
    case Said:
      // Diff's next copy read back goes too.
      at = Done;
      if (diff && ++current < read.size())
        return remove();
      return {};
    default:
      return {};
    }
  }

private:
  // Diff's copy just read back: one that could not be is kept, its window
  // said why, and the next is read; then a change is asked about. Out of
  // memory ends the read-backs: nothing more is read, asked or removed, and
  // every copy is kept.
  zpf::PlanStep diffChecked(int64_t result, const zpf::Text &t) {
    if (result == ZPFM_ERR_NO_MEM) {
      at = Done;
      return {};
    }
    if (result == ZPF_EXTERNAL_UNCHANGED || result == ZPF_EXTERNAL_CHANGED || result == ZPF_EXTERNAL_GONE) {
      read.push_back(copies[current]);
      changed = changed || result == ZPF_EXTERNAL_CHANGED;
    }
    if (++current < copies.size())
      return check(t);
    current = 0;
    at = Done;
    if (read.empty())
      return {};
    if (!changed)
      return remove();
    at = Modified;
    std::string located;
    for (const auto &c : read)
      located += (located.empty() ? "" : "\n") + c;
    zpf::PlanStep s = step(ZPF_PLAN_DIALOG, ZPF_EXTERNAL_PLAN_MODIFIED, panel, 0, "");
    s.title = words(ZPF_EXTERNAL_TEXT_MODIFIED_TITLE, t);
    s.text = words(ZPF_EXTERNAL_TEXT_MODIFIED, t, located);
    s.name = words(ZPF_EXTERNAL_TEXT_DISCARD, t);
    return s;
  }
  std::string title(const zpf::Text &t) const {
    return words(diff ? ZPF_EXTERNAL_TEXT_DIFF_TITLE : ZPF_EXTERNAL_TEXT_TITLE, t);
  }
  static std::string words(int64_t what, const zpf::Text &t, const std::string &argument = std::string()) {
    return worded([&](char *out, int64_t capacity) {
      return zpf_external_text(what, argument.c_str(), t.lookup, t.user, out, capacity);
    });
  }
  static std::string resultWords(int64_t result, const zpf::Text &t) {
    return worded([&](char *out, int64_t capacity) {
      return zpf_result_text(result, t.lookup, t.user, out, capacity);
    });
  }
  zpf::PlanStep noticeStep(const zpf::Text &t) {
    at = Noticed;
    zpf::PlanStep s = step(ZPF_PLAN_DIALOG, ZPF_EXTERNAL_PLAN_NOTICE, panel,
                           notice == ZPF_EXTERNAL_NOTICE_SHOW ? ZPF_EXTERNAL_PLAN_SHOW_AGAIN : 0, "");
    s.title = title(t);
    std::string located;
    for (const auto &c : copies)
      located += (located.empty() ? "" : "\n") + c;
    s.text = words(diff ? ZPF_EXTERNAL_TEXT_DIFF_NOTICE : ZPF_EXTERNAL_TEXT_NOTICE, t, located);
    // A program that ended sooner tells nothing of the file's use.
    if (notice == ZPF_EXTERNAL_NOTICE_LAUNCHER)
      s.text = words(ZPF_EXTERNAL_TEXT_LAUNCHER, t) + " " + s.text;
    s.name = words(diff ? ZPF_EXTERNAL_TEXT_DIFF_FINISHED : ZPF_EXTERNAL_TEXT_FINISHED, t);
    return s;
  }
  zpf::PlanStep check(const zpf::Text &t) {
    at = Checked;
    zpf::PlanStep s = step(ZPF_PLAN_RUN, ZPF_EXTERNAL_PLAN_CHECK, panel, 0, copies[current], member);
    s.text = words(ZPF_EXTERNAL_TEXT_KEPT, t, copies[current]);
    return s;
  }
  zpf::PlanStep remove() {
    at = Removed;
    return step(ZPF_PLAN_RUN, ZPF_EXTERNAL_PLAN_REMOVE, panel, 0, diff ? read[current] : copy, member);
  }
  enum At {
    Start,
    Noticed,
    Unsaved,
    Checked,
    Probed,
    Asked,
    Written,
    Listed,
    Modified,
    Removed,
    Said,
    Done
  };
  const int64_t panel;
  const std::string folder;
  const bool diff, unopened;
  const int64_t notice;
  std::string member, copy;
  std::vector<std::string> copies, read; // Diff's: staged, and read back
  size_t current = 0;                    // the copy a step names, of copies or read
  bool finished = false, changed = false;
  At at = Start;
};

// The levels a panel leaves, innermost first (zpf_route_leave_plan), as
// upstream's OpenParentArchiveFolder closes each archive opened inside
// another: a changed one is asked about, Yes writes it into the level above,
// and a failed update keeps the copy, naming it, as upstream keeps its temp
// file; why no recovery item was made for it or the copy did not go into the
// one made, and one left in the store, are said with it.
class LeavePlan final : public zpf::Planner {
public:
  LeavePlan(ZpfRoute *route, int64_t panel, int64_t leaving)
      : route(route), panel(panel), at(zpf_route_depth(route) - 1), last(at + 1 - leaving) {
    if (at < -1 || leaving < 0 || last < 0)
      throw int64_t(ZPFM_ERR_INVALID_ARG);
  }
  zpf::PlanStep next(int64_t result, const char *text, const zpf::Text &t) override {
    switch (state) {
    case Start:
      return advance(t);
    case Asked: {
      if (result != ZPF_PLAN_YES)
        return left(1, 0, t);
      state = Updating;
      zpf::PlanStep s = step(ZPF_PLAN_RUN, ZPF_LEAVE_PLAN_UPDATE, panel, at, "", name);
      s.title = words(ZPF_EXTERNAL_TEXT_UPDATE_TITLE, t);
      return s;
    }
    case Updating:
      if (result == ZPFM_OK)
        return left(0, 1, t);
      reason = text ? text : "";
      unmade.clear();
      unkept.clear();
      undiscarded.clear();
      state = Recovering;
      return step(ZPF_PLAN_RUN, ZPF_LEAVE_PLAN_RECOVERY, panel, 0, "");
    case Recovering:
      // The item's path is small bookkeeping: out of memory making it ends
      // 7zpfm (fatal_exit.hpp).
      if (result == ZPFM_ERR_NO_MEM)
        zpf::out_of_memory_exit();
      if (result != ZPFM_OK)
        unmade = text && *text ? std::string(text) : resultWords(result, t);
      if (result == ZPFM_OK && text && *text) {
        // Onto another filesystem the whole archive is copied: the
        // frontend's worker keeps it, and gives where before the level goes.
        unused = text;
        state = Keeping;
        zpf::PlanStep s = step(ZPF_PLAN_RUN, ZPF_LEAVE_PLAN_KEEP, panel, at, unused, name);
        s.title = words(ZPF_EXTERNAL_TEXT_UPDATE_TITLE, t);
        return s;
      }
      return beside(false, t);
    case Keeping:
      if (result != ZPFM_OK || !text || !*text) {
        // Why the copy did not go into the item, with the item's folder, a
        // cancel aside; out of memory, the worker's, is said as such.
        if (result != ZPFM_ERR_ABORTED)
          unkept = resultWords(result == ZPFM_OK ? ZPFM_ERR_INTERNAL : result, t) + " : " + unused;
        return beside(true, t);
      }
      kept = text;
      held = ZPFM_OK;
      return failed(t);
    case Discarded:
      // An item that could not be removed stays in the store, and is named.
      if (result < 0)
        undiscarded = text && *text ? std::string(text) : resultWords(result, t) + " : " + unused;
      return failed(t);
    case Said:
      return left(1, 0, t);
    default:
      return {};
    }
  }

private:
  // The next changed nested level, asked about; each level before it is
  // left at once.
  zpf::PlanStep advance(const zpf::Text &t) {
    for (; at >= last; --at) {
      ZpfOperationIdentity *raw = nullptr;
      const int64_t r = at > 0 ? zpf_route_level(route, at, &raw, nullptr, 0) : ZPFM_OK;
      level.reset(raw);
      if (r < 0)
        throw r;
      if (level && zpf_operation_identity_modified(level.get()) == ZPFM_TRUE) {
        name = worded(
            [&](char *out, int64_t capacity) { return zpf_route_level(route, at, nullptr, out, capacity); });
        state = Asked;
        zpf::PlanStep s = step(ZPF_PLAN_QUESTION, ZPF_PLAN_ASK_YES_NO, panel, 0, "", name);
        s.title = words(ZPF_EXTERNAL_TEXT_UPDATE_TITLE, t);
        s.text = words(ZPF_EXTERNAL_TEXT_UPDATE_QUESTION, t, name);
        return s;
      }
      zpf_route_leave(route, at, 0, 0);
    }
    state = Done;
    return {};
  }
  // Leaves the level asked about, discarded or updated, then the next.
  zpf::PlanStep left(int64_t discard, int64_t updated, const zpf::Text &t) {
    zpf_route_leave(route, at--, discard, updated);
    level.reset();
    return advance(t);
  }
  // The copy kept where it is: no recovery item was made, or the copy did not
  // go into the one made, which is removed.
  zpf::PlanStep beside(bool item, const zpf::Text &t) {
    kept.clear();
    const char *path = nullptr;
    held = zpf_operation_identity_keep(level.get(), &path);
    if (held == ZPFM_OK && path)
      kept = path;
    else if (held == ZPFM_OK)
      held = ZPFM_ERR_INTERNAL;
    if (!item)
      return failed(t);
    state = Discarded;
    return step(ZPF_PLAN_RUN, ZPF_LEAVE_PLAN_DISCARD, panel, 0, unused);
  }
  // "Cannot update file" with the copy kept, then why, why no recovery item
  // was made or why the copy did not go into the one made, and one that
  // could not be removed; a copy that could not be kept is not named as
  // kept.
  zpf::PlanStep failed(const zpf::Text &t) {
    std::string said = words(ZPF_EXTERNAL_TEXT_CANNOT_UPDATE, t, kept.empty() ? name : kept);
    if (!reason.empty())
      said += "\n" + reason;
    if (!unmade.empty())
      said += "\n" + zpf::frontend_text(ZPF_FRONTEND_TEXT_TEMP_FOLDER, unmade.c_str(), nullptr, t);
    if (!unkept.empty())
      said += "\n" + unkept;
    if (!undiscarded.empty())
      said += "\n" + zpf::frontend_text(ZPF_FRONTEND_TEXT_REMOVE_FOLDER, undiscarded.c_str(), nullptr, t);
    if (kept.empty()) {
      const std::string why = worded([&](char *out, int64_t capacity) {
        return zpf_result_text(held, t.lookup, t.user, out, capacity);
      });
      said += "\n" + worded([&](char *out, int64_t capacity) {
                return zpf_frontend_text(ZPF_FRONTEND_TEXT_CHANGES_NOT_KEPT, why.c_str(), nullptr, t.lookup,
                                         t.user, out, capacity);
              });
    }
    state = Said;
    return message(panel, words(ZPF_EXTERNAL_TEXT_UPDATE_TITLE, t), said);
  }
  static std::string words(int64_t what, const zpf::Text &t, const std::string &argument = std::string()) {
    return worded([&](char *out, int64_t capacity) {
      return zpf_external_text(what, argument.c_str(), t.lookup, t.user, out, capacity);
    });
  }
  static std::string resultWords(int64_t result, const zpf::Text &t) {
    return worded([&](char *out, int64_t capacity) {
      return zpf_result_text(result, t.lookup, t.user, out, capacity);
    });
  }
  enum At {
    Start,
    Asked,
    Updating,
    Recovering,
    Keeping,
    Discarded,
    Said,
    Done
  };
  ZpfRoute *const route;
  const int64_t panel;
  int64_t at, last; // the level asked about, and the outermost one left
  // Frees by a direct call: the throw check cannot prove a call through a
  // function pointer nounwind.
  struct IdentityFree {
    void operator()(ZpfOperationIdentity *p) const { zpf_operation_identity_free(p); }
  };
  std::unique_ptr<ZpfOperationIdentity, IdentityFree> level;
  std::string name, reason, kept;
  // Why no recovery item was made; the item the copy did not go into, why
  // not, and why it could not be removed.
  std::string unmade, unused, unkept, undiscarded;
  int64_t held = ZPFM_OK; // why the copy could not be kept
  At state = Start;
};
} // namespace

std::unique_ptr<zpf::Planner> zpf::extract_plan(const ZpfPlanInput &input, int64_t which) {
  return std::unique_ptr<Planner>(new ExtractPlan(input, which));
}
std::unique_ptr<zpf::Planner> zpf::generate_plan(const ZpfPlanInput &input, const Text &) {
  return std::unique_ptr<Planner>(new GeneratePlan(input));
}
std::unique_ptr<zpf::Planner> zpf::transfer_plan(const ZpfPlanInput &input, bool move, bool same,
                                                 const Text &t) {
  return std::unique_ptr<Planner>(new TransferPlan(input, move, same, t));
}
std::unique_ptr<zpf::Planner> zpf::delete_plan(const ZpfPlanInput &input, bool permanent, const Text &t) {
  return std::unique_ptr<Planner>(new DeletePlan(input, permanent, t));
}
std::unique_ptr<zpf::Planner> zpf::add_plan(const ZpfPlanInput &input, const char *format, bool email,
                                            const Text &t) {
  return std::unique_ptr<Planner>(new AddPlan(input, format, email, t));
}
std::unique_ptr<zpf::Planner> zpf::name_plan(const ZpfPlanInput &input, int64_t operation, const Text &t) {
  return std::unique_ptr<Planner>(new NamePlan(input, operation, t));
}
std::unique_ptr<zpf::Planner> zpf::comment_plan(const ZpfPlanInput &input, const Text &t) {
  return std::unique_ptr<Planner>(new CommentPlan(input, t));
}
std::unique_ptr<zpf::Planner> zpf::link_plan(const ZpfPlanInput &input, const Text &t) {
  return std::unique_ptr<Planner>(new LinkPlan(input, t));
}
std::unique_ptr<zpf::Planner> zpf::parts_plan(const ZpfPlanInput &input, bool split, const Text &t) {
  return std::unique_ptr<Planner>(new PartsPlan(input, split, t));
}
std::unique_ptr<zpf::Planner> zpf::clipboard_plan(const ZpfPlanInput &input, bool cut, const Text &t) {
  return std::unique_ptr<Planner>(new ClipboardPlan(input, cut, t));
}
std::unique_ptr<zpf::Planner> zpf::paste_plan(const ZpfPlanInput &input, const Text &t) {
  return std::unique_ptr<Planner>(new PastePlan(input, t));
}
std::unique_ptr<zpf::Planner> zpf::drop_plan(const ZpfPlanInput &input, const Text &t) {
  return std::unique_ptr<Planner>(new DropPlan(input, t));
}
std::unique_ptr<zpf::Planner> zpf::drag_end_plan(const ZpfPlanInput &input, const Text &) {
  return std::unique_ptr<Planner>(new DragEndPlan(input));
}
std::unique_ptr<zpf::Planner> zpf::external_plan(const ZpfPlanInput &input, const Text &) {
  return std::unique_ptr<Planner>(new ExternalPlan(input));
}
std::unique_ptr<zpf::Planner> zpf::leave_plan(ZpfRoute *route, int64_t panel, int64_t leaving) {
  return std::unique_ptr<Planner>(new LeavePlan(route, panel, leaving));
}
