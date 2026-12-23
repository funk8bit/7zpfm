// The file clipboard on the display's GdkClipboard, as Qt's
// file_clipboard.cpp writes and reads it: Copy and Cut as the core plans
// them, the files in Linux's formats with Copy's names as text; Paste of
// this process's own Copy or Cut from its source, and of another program's
// files once the formats it offers have been read (G-15). Drags from the
// panels and drops on them, as Qt's drag session and drops: the meaning
// the core's (zpf_transfer_drop), what follows its plans' ("ZPF_DROP",
// "ZPF_DRAG_END"), and Ark's deferred drag over GDBus.
//
// GDK's "changed" signal is not Qt's revision count here: on Wayland the
// compositor offers the selection again each time the focus moves to a
// window (weston does), and GDK reports each offer as a change, so a
// progress window that shows would read as another program's Copy. What
// the clipboard holds is compared instead, by Copy's check and by Paste's
// clear alike: this process's content itself, another program's formats
// and, once GDK has said "changed", the bytes they give, read again
// (ClipboardHeld, stillHeld). A read made through an offer the compositor
// has replaced gives nothing, and is made again (readCurrent).
#include "operations.h"

#include "../../abi/archive/zpfm_operation_mutation.h"
#include "../../abi/commands/zpfm_command_gate.h"
#include "../../abi/linux/zpfm_linux_dnd.h"
#include "../../abi/naming/zpfm_naming.h"
#include "../../abi/scratch/zpfm_scratch.h"
#include "../../abi/transfer/zpfm_transfer_run.h"
#include "../../abi/transfer/zpfm_transfer_target.h"
#include "../../abi/tree/zpfm_tree.h"
#include "compress_dialog.h"
#include "localisation.h"
#include "message.h"
#include "os_names.h"
#include "panel.h"
#include "progress_window.h"
#include "seams.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace {

// Linux's formats, in zpf_file_list_decode's order.
const std::array<int64_t, 3> listFormats = {ZPF_FILE_LIST_URIS, ZPF_FILE_LIST_GNOME, ZPF_FILE_LIST_KDE_CUT};
const char *const ownKey = "zpf-own-files";
int reads = 0;

// This process's own Copy or Cut, which its Paste runs from: the folder as
// the panel showed it, the items as the plan named them (a Flat View item's
// path below it), an archive view's identity, and whether they were cut. A
// Cut is used once, and an archive's items need the archive as it was; files
// on disk are taken as they are now.
struct OwnFiles {
  std::string folder;
  std::vector<std::string> names;
  ZpfGtkPanel::Identity retained;
  bool cut = false, consumed = false;
  // ZPFM_OK while it can be taken, ZPFM_ERR_CHANGED once it cannot; an
  // archive's check that fails, out of memory included, gives its failure,
  // never "changed".
  int64_t check() const {
    return consumed ? ZPFM_ERR_CHANGED : retained ? zpf_operation_identity_check(retained.get()) : ZPFM_OK;
  }
};

void forgetOwn(gpointer own) {
  zpfBarrier([&] { delete static_cast<std::shared_ptr<OwnFiles> *>(own); });
}

// The own Copy or Cut the clipboard holds, marked on the content this
// process set (GDK gives the content only while it is this process's); none
// for another program's.
std::shared_ptr<OwnFiles> ownFiles(GdkClipboard *clipboard) {
  GdkContentProvider *held = gdk_clipboard_get_content(clipboard);
  const auto *own =
      held ? static_cast<const std::shared_ptr<OwnFiles> *>(g_object_get_data(G_OBJECT(held), ownKey))
           : nullptr;
  return own ? *own : nullptr;
}

// The clipboard noted at one moment, as GDK tells it without a read: this
// process's content, or with none its formats (another program's; an empty
// clipboard's none, whoever the display says holds it); later, whether it
// looks the same, and how often GDK has said "changed" since. This
// process's content is told by the content itself. Another program's
// clipboard replaced by one of the same formats looks the same, and GDK
// says "changed" of it as of the same offer made again: the bytes its
// formats give tell those apart (stillHeld).
class ClipboardHeld {
public:
  explicit ClipboardHeld(GdkClipboard *clipboard)
      : clipboard_{GDK_CLIPBOARD(g_object_ref(clipboard))}, formats_{formats()},
        signal_{g_signal_connect(clipboard, "changed", G_CALLBACK(clipboardChanged), this)} {
    if (GdkContentProvider *held = gdk_clipboard_get_content(clipboard_))
      content_ = GDK_CONTENT_PROVIDER(g_object_ref(held));
  }
  ~ClipboardHeld() {
    g_signal_handler_disconnect(clipboard_, signal_);
    if (content_)
      g_object_unref(content_);
    g_object_unref(clipboard_);
  }
  ClipboardHeld(const ClipboardHeld &) = delete;
  ClipboardHeld &operator=(const ClipboardHeld &) = delete;
  GdkClipboard *clipboard() const { return clipboard_; }
  // Whether it held this process's content when noted.
  bool local() const { return content_ != nullptr; }
  bool looksSame() const {
    return gdk_clipboard_get_content(clipboard_) == content_ && formats() == formats_;
  }
  unsigned changes() const { return changes_; }

private:
  static void clipboardChanged(GdkClipboard *, gpointer held) {
    zpfBarrier([&] { ++static_cast<ClipboardHeld *>(held)->changes_; });
  }
  std::string formats() const {
    char *text = gdk_content_formats_to_string(gdk_clipboard_get_formats(clipboard_));
    std::string out = text;
    g_free(text);
    return out;
  }
  GdkClipboard *clipboard_;
  GdkContentProvider *content_ = nullptr;
  std::string formats_;
  gulong signal_;
  unsigned changes_ = 0;
};

// Another program's files being read (G-15): each format of types the
// clipboard or the drop (source) offers asked for at once, as Qt's Paste
// reads the clipboard at the moment of Paste, so a change meanwhile does not
// mix two programs' formats; then, once every read has ended, what they
// read. ponytail: a read another program never answers keeps its Paste or
// drop pending (GDK's reads have no deadline on Wayland); a later one reads
// afresh.
struct Reading {
  Reading(GObject *source, std::vector<const char *> types, std::function<void(Reading &)> then)
      : source{G_OBJECT(g_object_ref(source))}, types{std::move(types)}, then{std::move(then)} {
    got.resize(this->types.size());
    bytes.resize(this->types.size());
    ++reads;
  }
  ~Reading() {
    g_object_unref(source);
    --reads;
  }
  Reading(const Reading &) = delete;
  Reading &operator=(const Reading &) = delete;
  GdkClipboard *clipboard() const { return GDK_CLIPBOARD(source); }
  // A GdkClipboard, or a GdkDrop.
  GObject *source;
  std::vector<const char *> types;
  std::function<void(Reading &)> then;
  int pending = 0;
  // Each format's bytes, where it was read.
  std::vector<bool> got;
  std::vector<std::string> bytes;
  // The first read that failed, in the toolkit's words.
  std::string failure;
};

// Linux's formats, as a clipboard's reads ask for them.
std::vector<const char *> listTypes() {
  std::vector<const char *> types;
  for (const int64_t format : listFormats)
    types.push_back(zpf_file_list_format(format));
  return types;
}
struct FormatRead {
  Reading *reading;
  size_t format;
};

void readsEnded(Reading *reading) {
  const std::unique_ptr<Reading> ended(reading);
  reading->then(*reading);
}

void formatEnded(FormatRead *one, GError *error) {
  Reading *reading = one->reading;
  delete one;
  if (error && reading->failure.empty())
    reading->failure = error->message;
  if (error)
    g_error_free(error);
  if (--reading->pending == 0)
    readsEnded(reading);
}

// A format's stream read to its end.
void formatDrained(GObject *stream, GAsyncResult *result, gpointer data) {
  zpfBarrier([&] {
    auto *one = static_cast<FormatRead *>(data);
    GError *error = nullptr;
    if (g_output_stream_splice_finish(G_OUTPUT_STREAM(stream), result, &error) >= 0) {
      auto *memory = G_MEMORY_OUTPUT_STREAM(stream);
      if (const auto *bytes = static_cast<const char *>(g_memory_output_stream_get_data(memory)))
        one->reading->bytes[one->format].assign(bytes, g_memory_output_stream_get_data_size(memory));
      one->reading->got[one->format] = true;
    }
    g_object_unref(stream);
    formatEnded(one, error);
  });
}

void formatOpened(GObject *source, GAsyncResult *result, gpointer data) {
  zpfBarrier([&] {
    auto *one = static_cast<FormatRead *>(data);
    GError *error = nullptr;
    GInputStream *in = GDK_IS_DROP(source)
                           ? gdk_drop_read_finish(GDK_DROP(source), result, nullptr, &error)
                           : gdk_clipboard_read_finish(GDK_CLIPBOARD(source), result, nullptr, &error);
    if (!in) {
      formatEnded(one, error);
      return;
    }
    GOutputStream *out = g_memory_output_stream_new_resizable();
    g_output_stream_splice_async(
        out, in,
        GOutputStreamSpliceFlags(G_OUTPUT_STREAM_SPLICE_CLOSE_SOURCE | G_OUTPUT_STREAM_SPLICE_CLOSE_TARGET),
        G_PRIORITY_DEFAULT, nullptr, formatDrained, one);
    g_object_unref(in);
  });
}

// The reads begun; nothing offered ends them at once.
void readFormats(Reading *reading) {
  GdkDrop *drop = GDK_IS_DROP(reading->source) ? GDK_DROP(reading->source) : nullptr;
  GdkContentFormats *offered =
      drop ? gdk_drop_get_formats(drop) : gdk_clipboard_get_formats(reading->clipboard());
  for (size_t i = 0; i < reading->types.size(); ++i) {
    const char *types[] = {reading->types[i], nullptr};
    if (!gdk_content_formats_contain_mime_type(offered, types[0]))
      continue;
    ++reading->pending;
    if (drop)
      gdk_drop_read_async(drop, types, G_PRIORITY_DEFAULT, nullptr, formatOpened, new FormatRead{reading, i});
    else
      gdk_clipboard_read_async(reading->clipboard(), types, G_PRIORITY_DEFAULT, nullptr, formatOpened,
                               new FormatRead{reading, i});
  }
  if (!reading->pending)
    readsEnded(reading);
}

// What a clipboard's formats gave when they were read (a Reading's types,
// got and bytes).
struct FormatBytes {
  std::vector<const char *> types;
  std::vector<bool> got;
  std::vector<std::string> bytes;
};

// The reads stillHeld makes at most, and readCurrent.
const int heldRounds = 3;

// Whether a read gave nothing for a format the clipboard offered.
bool emptied(const Reading &read) {
  for (size_t i = 0; i < read.got.size(); ++i)
    if (read.got[i] && read.bytes[i].empty())
      return true;
  return false;
}

// held's clipboard's types read (readFormats); once the reads have ended,
// the offers the compositor sent meanwhile taken (gdk_display_sync), and
// the clipboard read again if GDK took one during them and a format gave
// nothing, rounds reads at most; then with the last read and whether GDK
// said "changed" during it. weston (13) answers a read only through the
// newest offer it has sent a client and closes an older one's pipe
// unwritten, and it sends a new offer at each focus change, among this
// process's windows too; GDK reads through the last offer it has taken. So
// a read made after the focus moved, before GDK took the new offer, gives
// no bytes and no error, and that offer was sent before the read was
// answered: the sync's reply comes after it.
void readCurrent(const std::shared_ptr<ClipboardHeld> &held, const std::vector<const char *> &types,
                 int rounds, const std::function<void(Reading &, bool)> &then) {
  const unsigned at = held->changes();
  readFormats(new Reading(G_OBJECT(held->clipboard()), types, [=](Reading &read) {
    gdk_display_sync(gdk_clipboard_get_display(held->clipboard()));
    const bool changed = held->changes() != at;
    if (changed && emptied(read) && rounds > 1)
      readCurrent(held, types, rounds - 1, then);
    else
      then(read, changed);
  }));
}

// Whether held's clipboard still holds what it held when noted, was what
// its formats gave then: told to then once it is known, never a newer
// clipboard taken for it. One that looks the same is read again. This
// process's content is then told by the bytes; another program's also needs
// a read during which GDK said no "changed", since the bytes of a read it
// did say so during may be those of an offer replaced meanwhile, or none
// (readCurrent): it is read once more, rounds reads at most. A read that
// fails, other bytes, or changes that do not stop, cannot tell, and it is
// taken as not held.
void stillHeld(const std::shared_ptr<ClipboardHeld> &held, const std::shared_ptr<const FormatBytes> &was,
               int rounds, const std::function<void(bool)> &then) {
  if (!held->looksSame()) {
    then(false);
    return;
  }
  readCurrent(held, was->types, 1, [=](Reading &now, bool changed) {
    const bool same = now.failure.empty() && now.got == was->got && now.bytes == was->bytes;
    if (!held->looksSame())
      then(false);
    else if (held->local() || !changed)
      then(same);
    else if ((same || emptied(now)) && rounds > 1)
      stillHeld(held, was, rounds - 1, then);
    else
      then(false);
  });
}

// The clipboard as Copy's plan found it, with what another program's
// formats gave before the plan first waited (was: none until they are read,
// or when a read failed).
struct CopyFound {
  explicit CopyFound(GdkClipboard *clipboard) : held{std::make_shared<ClipboardHeld>(clipboard)} {}
  std::shared_ptr<ClipboardHeld> held;
  bool begun = false, ended = false;
  std::shared_ptr<const FormatBytes> was;
};

// Another program's clipboard read, once (readCurrent), each format it
// offers whole: the bytes Copy's PUBLISH compares. The file transfer
// portal's formats are left out: a read of one starts a transfer and gives a
// key of its own each time. ponytail: every other format is read into
// memory, whatever its size, and kept until the plan ends; the upgrade is a
// digest of each stream.
void readFound(const std::shared_ptr<CopyFound> &found) {
  if (found->begun || found->held->local())
    return;
  found->begun = true;
  gsize count = 0;
  const char *const *offered =
      gdk_content_formats_get_mime_types(gdk_clipboard_get_formats(found->held->clipboard()), &count);
  std::vector<const char *> types;
  for (gsize i = 0; i < count; ++i)
    if (!g_str_has_prefix(offered[i], "application/vnd.portal."))
      types.push_back(offered[i]);
  readCurrent(found->held, types, heldRounds, [found](Reading &read, bool) {
    found->ended = true;
    if (read.failure.empty())
      found->was = std::make_shared<const FormatBytes>(FormatBytes{read.types, read.got, read.bytes});
  });
}

// How long Copy's PUBLISH waits for another program's clipboard to be read.
const guint foundWaitMs = 3000;
gboolean foundLate(gpointer late) {
  return zpfBarrier([&]() -> gboolean {
    *static_cast<bool *>(late) = true;
    return G_SOURCE_REMOVE;
  });
}

// Whether the clipboard is still the one Copy's plan found, at its PUBLISH.
// Another program's that GDK has said "changed" of since is read again
// (stillHeld), the main loop run meanwhile for foundWaitMs at most; one
// that cannot be told in that time is taken as replaced, and kept.
// ponytail: that wait shows no window, so the main window takes input
// meanwhile, as between two commands; the upgrade is reading while the
// export's progress window still shows.
bool stillFound(const std::shared_ptr<CopyFound> &found) {
  if (!found->held->looksSame())
    return false;
  if (found->held->local() || !found->held->changes())
    return true;
  if (!found->begun)
    return false;
  struct Told {
    bool known = false, still = false;
  };
  const auto told = std::make_shared<Told>();
  bool late = false;
  const guint timer = g_timeout_add(foundWaitMs, foundLate, &late);
  const auto until = [&late](const bool &done) {
    while (!done && !late)
      g_main_context_iteration(nullptr, TRUE);
  };
  until(found->ended);
  if (found->was) {
    stillHeld(found->held, found->was, heldRounds, [told](bool yes) {
      told->known = true;
      told->still = yes;
    });
    until(told->known);
  }
  if (!late)
    g_source_remove(timer);
  return told->still;
}

std::string joined(const std::string &folder, const std::string &name) {
  return !folder.empty() && folder.back() == '/' ? folder + name : folder + "/" + name;
}

// Paste as the core plans it (zpf_command_plan): own, this process's Copy or
// Cut, run from its source; else another program's files, as read
// (pasted), decoded, moved for its cut. Into the folder panel shows now.
void pasteFiles(ZpfGtkPanel *panel, GdkClipboard *clipboard, const std::shared_ptr<OwnFiles> &own,
                const Reading *pasted) {
  GtkWindow *parent = panel->owner();
  const std::string title = zpfTr("File clipboard"), folder = panel->path();
  std::vector<std::string> paths;
  bool move = own && own->cut;
  if (!own) {
    ZpfFileList *list = nullptr;
    const int64_t decoded = zpf_file_list_decode(
        pasted->got[0] ? pasted->bytes[0].data() : nullptr, int64_t(pasted->bytes[0].size()),
        pasted->got[1] ? pasted->bytes[1].data() : nullptr, int64_t(pasted->bytes[1].size()),
        pasted->got[2] ? pasted->bytes[2].data() : nullptr, int64_t(pasted->bytes[2].size()), &list);
    if (decoded != ZPFM_OK) {
      zpfBox(parent, title,
             decoded > 0 ? zpfCoreText(zpf_file_list_refusal_text, decoded) : zpfEngineError(decoded));
      return;
    }
    for (int64_t i = 0; i < zpf_file_list_count(list); ++i)
      paths.emplace_back(zpf_file_list_path(list, i));
    move = zpf_file_list_cut(list) != 0;
    zpf_file_list_free(list);
  }
  ZpfmFolder *shown = panel->folder();
  const auto identity = panel->identity();
  if (!shown)
    return;
  if (panel->inspection() && !identity) {
    zpfBox(parent, title, zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
    return;
  }
  std::vector<const char *> items;
  for (const auto &item : own ? own->names : paths)
    items.push_back(item.c_str());
  const ZpfPlanInput input{0,
                           shown,
                           nullptr,
                           (own ? ZPF_PASTE_PLAN_OWN : 0) | (move ? ZPF_PASTE_PLAN_MOVE : 0),
                           folder.c_str(),
                           nullptr,
                           ZPFM_OK,
                           items.data(),
                           int64_t(items.size())};
  zpfFollowPlan(
      parent, title, "IDM_EDIT_PASTE", input,
      [&](const ZpfPlanStep &step, std::string &given, bool &gave) -> int64_t {
        // A move out of an archive asks first: Yes or No, No the default,
        // the items below.
        if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_PASTE_PLAN_MOVE_OUT))
          return zpfAsk(parent, step.title, step.text, {zpfTr("&Yes"), zpfTr("&No")}, 1, 1, {}, nullptr,
                        "question", step.path) == 0
                     ? ZPF_PLAN_YES
                     : ZPF_PLAN_NO;
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfBox(parent, step.title, step.text);
          return ZPF_PLAN_OK;
        }
        // Whether the own Copy or Cut can still be pasted, and the archive
        // a move out of it changes.
        if (step.what == ZPF_PASTE_PLAN_SOURCE) {
          const char *physical = nullptr;
          if (own->retained &&
              zpf_operation_identity_get(own->retained.get(), ZPF_OPERATION_IDENTITY_PHYSICAL, &physical) ==
                  ZPFM_OK &&
              physical) {
            given = physical;
            gave = true;
          }
          return own->check();
        }
        // Cleared only while it holds what was pasted, never a newer one:
        // the own Copy or Cut itself, or another program's, noted as its
        // formats are read again and cleared once they have given the same
        // bytes, if it is still that one (stillHeld).
        if (step.what == ZPF_PASTE_PLAN_CLEAR) {
          if (own && ownFiles(clipboard) == own)
            gdk_clipboard_set_content(clipboard, nullptr);
          if (!own && !ownFiles(clipboard)) {
            const auto held = std::make_shared<ClipboardHeld>(clipboard);
            stillHeld(
                held,
                std::make_shared<const FormatBytes>(FormatBytes{pasted->types, pasted->got, pasted->bytes}),
                heldRounds, [held](bool still) {
                  if (still)
                    gdk_clipboard_set_content(held->clipboard(), nullptr);
                });
          }
          return ZPFM_OK;
        }
        // A Cut is used once its destination is known, before anything runs.
        if (own && (step.flags & ZPF_PASTE_PLAN_MOVE))
          own->consumed = true;
        const std::vector<const char *> run(step.items, step.items + step.count);
        return zpfRunTransfer(parent, own ? own->retained : nullptr, own ? own->folder : std::string(), run,
                              identity, step.path, ZPF_TARGET_OTHER_PANEL,
                              (step.flags & ZPF_PASTE_PLAN_MOVE) != 0);
      },
      [&](const ZpfPlanStep &) {
        // Listed again unless it has since shown another folder: an
        // archive's view only once the archive has changed.
        if (panel->folder() != shown || panel->identity() != identity)
          return;
        if (identity && zpf_operation_identity_check(identity.get()) != ZPFM_ERR_CHANGED)
          return;
        std::string error;
        if (!panel->refresh(&error) && !error.empty())
          zpfBox(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED), error);
      });
}

} // namespace

GdkContentProvider *zpfFileListContent(const std::vector<std::string> &paths, bool cut,
                                       const std::string &text) {
  std::vector<const char *> list;
  for (const auto &path : paths)
    list.push_back(path.c_str());
  std::vector<GdkContentProvider *> parts;
  for (const int64_t format : listFormats) {
    const int64_t size = zpf_file_list_encode(format, list.data(), int64_t(list.size()), cut, nullptr, 0);
    if (size == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    // A path that is not absolute (never given here) leaves the format out.
    if (size < 0)
      continue;
    std::string bytes(size_t(size), '\0');
    if (zpf_file_list_encode(format, list.data(), int64_t(list.size()), cut, &bytes[0], size) != size)
      throw std::bad_alloc();
    GBytes *held = g_bytes_new(bytes.data(), bytes.size());
    parts.push_back(gdk_content_provider_new_for_bytes(zpf_file_list_format(format), held));
    g_bytes_unref(held);
  }
  // As plain text, GDK's text types (text/plain, UTF8_STRING...).
  if (!text.empty())
    parts.push_back(gdk_content_provider_new_typed(G_TYPE_STRING, text.c_str()));
  return gdk_content_provider_new_union(parts.data(), parts.size());
}

bool zpfClipboardFiles(GdkClipboard *clipboard) {
  // A check that fails offers Paste, which says why.
  if (const auto own = ownFiles(clipboard))
    return own->check() != ZPFM_ERR_CHANGED;
  GdkContentFormats *offered = gdk_clipboard_get_formats(clipboard);
  return gdk_content_formats_contain_mime_type(offered, zpf_file_list_format(ZPF_FILE_LIST_URIS)) ||
         gdk_content_formats_contain_mime_type(offered, zpf_file_list_format(ZPF_FILE_LIST_GNOME));
}

int zpfClipboardReads() {
  return reads;
}

// Copy and Cut as the core plans them (zpf_command_plan), as Qt's copy():
// Tree view's question for Cut, an archive's items exported for other
// programs (this process pastes from the archive itself), and the clipboard
// written unless another program replaced it meanwhile.
void zpfClipboardCopy(ZpfGtkPanel *panel, bool cut, GtkWindow *parent) {
  const std::string title = zpfTr("File clipboard"), folder = panel->path();
  ZpfmFolder *shown = panel->folder();
  const auto identity = panel->identity();
  if (!shown)
    return;
  if (panel->inspection() && !identity) {
    zpfBox(parent, title, zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
    return;
  }
  // The clipboard noted as the plan is made, for its PUBLISH step.
  const auto found = std::make_shared<CopyFound>(gtk_widget_get_clipboard(panel->widget()));
  std::unique_ptr<ZpfGtkScratchItem> stage;
  const ZpfPlanInput input{0, shown, nullptr, 0, folder.c_str(), nullptr, ZPFM_OK, nullptr, 0};
  zpfFollowPlan(
      parent, title, cut ? "IDM_EDIT_CUT" : "IDM_EDIT_COPY", input,
      [&](const ZpfPlanStep &step, std::string &given, bool &gave) -> int64_t {
        // Another program's clipboard is read before the plan first waits
        // (a question, the export): nothing replaces it sooner.
        if (step.kind == ZPF_PLAN_QUESTION || step.what == ZPF_CLIPBOARD_PLAN_STAGE)
          readFound(found);
        // Tree view: Cut asks about selected items in collapsed folders.
        if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_CLIPBOARD_PLAN_HIDDEN)) {
          const int said =
              zpfAsk(parent, step.title, step.text, {zpfTr("&Yes"), zpfTr("&No"), zpfTr("&Cancel")}, 2, 2, {},
                     nullptr, "hiddenItems");
          return said == 0 ? ZPF_PLAN_YES : said == 1 ? ZPF_PLAN_NO : ZPF_PLAN_CANCEL;
        }
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfBox(parent, step.title, step.text);
          return ZPF_PLAN_OK;
        }
        if (step.what == ZPF_CLIPBOARD_PLAN_STAGE) {
          stage = std::make_unique<ZpfGtkScratchItem>(ZPF_SCRATCH_EXPORTS);
          given = stage->path.empty() ? stage->error : stage->path;
          gave = true;
          return stage->path.empty() ? ZPFM_ERR_WRITE : ZPFM_OK;
        }
        if (step.what == ZPF_CLIPBOARD_PLAN_EXPORT) {
          const std::vector<const char *> run(step.items, step.items + step.count);
          return zpfRunTransfer(parent, identity, step.path, run, nullptr, step.name, ZPF_TARGET_OTHER_PANEL,
                                false);
        }
        if (step.what == ZPF_CLIPBOARD_PLAN_DISCARD) {
          if (!stage || stage->remove())
            return ZPFM_OK;
          given = stage->error;
          gave = true;
          return ZPFM_ERR_WRITE;
        }
        if (!stillFound(found))
          return ZPF_CLIPBOARD_PLAN_REPLACED;
        auto own = std::make_shared<OwnFiles>();
        own->folder = folder;
        own->names.assign(step.items, step.items + step.count);
        own->retained = identity;
        own->cut = (step.flags & ZPF_CLIPBOARD_PLAN_CUT) != 0;
        // Other programs read the files, an archive's where its export
        // wrote them; Copy's names go as text too (DIVERGENCES.md).
        // A written name that cannot be made, out of memory included, ends
        // the export: nothing is published, and the plan says why.
        std::vector<std::string> paths;
        for (const auto &name : own->names) {
          std::string written;
          if (const int64_t named = *step.name ? panel->writtenName(name, &written) : ZPFM_OK;
              named != ZPFM_OK)
            return named;
          paths.push_back(*step.name ? joined(step.name, written) : joined(folder, name));
        }
        GdkContentProvider *content =
            zpfFileListContent(paths, (step.flags & ZPF_CLIPBOARD_PLAN_MOVE) != 0, step.text);
        g_object_set_data_full(G_OBJECT(content), ownKey, new std::shared_ptr<OwnFiles>(own), forgetOwn);
        const bool set = gdk_clipboard_set_content(found->held->clipboard(), content);
        g_object_unref(content);
        // The export stays until Delete Temporary Files removes it.
        return set ? ZPFM_OK : ZPFM_ERR_WRITE;
      },
      [](const ZpfPlanStep &) {});
}

void zpfClipboardPaste(ZpfGtkPanel *panel) {
  GdkClipboard *clipboard = gtk_widget_get_clipboard(panel->widget());
  if (const auto own = ownFiles(clipboard)) {
    pasteFiles(panel, clipboard, own, nullptr);
    return;
  }
  // The panel held weakly: one that has gone by the reads' end takes
  // nothing. A read made through an offer the compositor has replaced is
  // made again (readCurrent).
  std::shared_ptr<GWeakRef> alive(new GWeakRef, [](GWeakRef *ref) {
    g_weak_ref_clear(ref);
    delete ref;
  });
  g_weak_ref_init(alive.get(), panel->widget());
  readCurrent(std::make_shared<ClipboardHeld>(clipboard), listTypes(), heldRounds,
              [panel, alive](Reading &read, bool) {
                GObject *widget = static_cast<GObject *>(g_weak_ref_get(alive.get()));
                if (!widget)
                  return;
                g_object_unref(widget);
                if (!read.failure.empty())
                  zpfBox(panel->owner(), zpfTr("File clipboard"), read.failure);
                else
                  pasteFiles(panel, read.clipboard(), nullptr, &read);
              });
}

// ---------------------------------------------------------------- drag and drop

namespace {

// 7zpfm's own drags carry this format, "left" or "right" for the mouse
// button, so that another 7zpfm window takes them as upstream takes a drag
// from 7-Zip in any process (its registered "7-Zip::SetTargetFolder"): copied
// or moved, not made an archive (Qt's).
const char *const dragMark = "application/x-7zpfm-drag";
const char *const ownDragKey = "zpf-own-drag";
const char *const dropReadKey = "zpf-drop-read";
// A drop's plan, a drag's export, a drop's Add or Ark's extraction runs: no
// other is taken meanwhile (Qt's busy_). ponytail: one for every panel,
// where Qt keeps one a view.
bool busy = false;
struct Busy {
  bool was = busy;
  Busy() { busy = true; }
  ~Busy() { busy = was; }
  Busy(const Busy &) = delete;
  Busy &operator=(const Busy &) = delete;
};
// The drops whose work has not ended (zpfDropsRunning).
int running = 0;
struct Running {
  Running() { ++running; }
  ~Running() { --running; }
  Running(const Running &) = delete;
  Running &operator=(const Running &) = delete;
};

// A window whose panels take drops (zpfAcceptDrops).
struct DropWindow {
  GtkWindow *window;
  const ZpfEngineLink *link;
  std::array<ZpfGtkPanel *, 2> panels;
  std::function<int()> active;
  std::function<bool()> two;
};
std::vector<std::unique_ptr<DropWindow>> &dropWindows() {
  static std::vector<std::unique_ptr<DropWindow>> all;
  return all;
}
// The window of a panel that takes drops, NULL for one that has gone.
DropWindow *windowOf(const ZpfGtkPanel *panel) {
  for (const auto &w : dropWindows())
    if (panel && (w->panels[0] == panel || w->panels[1] == panel))
      return w.get();
  return nullptr;
}
DropWindow *windowOf(const GtkWindow *window) {
  for (const auto &w : dropWindows())
    if (w->window == window)
      return w.get();
  return nullptr;
}
int64_t indexOf(const DropWindow &w, const ZpfGtkPanel *panel) {
  return w.panels[1] == panel ? 1 : 0;
}

std::vector<const char *> cstrings(const std::vector<std::string> &list) {
  std::vector<const char *> out;
  for (const auto &item : list)
    out.push_back(item.c_str());
  return out;
}

// The names an operation takes: a folder and items below it selected
// together (Flat View) give the folder alone (zpf_names_topmost). False, with
// the reason, when they cannot be worked out (out of memory).
bool topmost(const std::vector<std::string> &names, std::vector<std::string> *out, std::string *error) {
  const std::vector<const char *> list = cstrings(names);
  std::vector<int64_t> kept(list.size(), 1);
  if (const int64_t r = zpf_names_topmost(list.data(), int64_t(list.size()), kept.data()); r < 0) {
    *error = zpfEngineError(r);
    return false;
  }
  out->clear();
  for (size_t i = 0; i < kept.size(); ++i)
    if (kept[i])
      out->push_back(names[i]);
  return true;
}

// The core's check of absolute paths (zpf_transfer_sources_check), its
// refusal in the core's words.
bool sourcesChecked(const std::vector<std::string> &paths, std::string *error) {
  const std::vector<const char *> items = cstrings(paths);
  int64_t index = -1, errnum = 0;
  const int64_t reason = zpf_transfer_sources_check(items.data(), int64_t(items.size()), &index, &errnum);
  if (reason == ZPF_SOURCES_OK)
    return true;
  if (error)
    *error = reason < 0 ? zpfEngineError(reason)
                        : zpfCoreText(zpf_transfer_sources_text, reason,
                                      index >= 0 && size_t(index) < items.size() ? items[size_t(index)] : "",
                                      errnum);
  return false;
}

// An export that was not handed out is removed; one that cannot be says why.
void discard(GtkWindow *parent, ZpfGtkScratchItem &stage, const std::string &title) {
  if (!stage.remove())
    zpfBox(parent, title, zpfFrontendText(ZPF_FRONTEND_TEXT_REMOVE_FOLDER, stage.error.c_str()));
}

GdkContentProvider *bytesContent(const char *type, const std::string &text) {
  GBytes *held = g_bytes_new(text.data(), text.size());
  GdkContentProvider *content = gdk_content_provider_new_for_bytes(type, held);
  g_bytes_unref(held);
  return content;
}

// The session bus, NULL without one (a drag then exports, as Qt's).
GDBusConnection *sessionBus() {
  static GDBusConnection *bus = nullptr;
  if (!bus)
    bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
  return bus;
}

// KDE's deferred drag of an archive's items (Ark's protocol), its rules the
// Linux layer's (ZpfArkRequest): this process's object on the session bus,
// used once, for ZPF_ARK_LIFETIME_MS; the items are extracted where the
// program they are dropped on asks.
struct ArkOffer {
  ZpfArkRequest request{sizeof(ZpfArkRequest), 0, {}};
  guint object = 0, expiry = 0;
  ZpfGtkPanel *panel = nullptr;
  std::string folder;
  std::vector<std::string> names;
  ZpfGtkPanel::Identity retained;
  ArkOffer() = default;
  ArkOffer(const ArkOffer &) = delete;
  ArkOffer &operator=(const ArkOffer &) = delete;
  ~ArkOffer() {
    if (object)
      g_dbus_connection_unregister_object(sessionBus(), object);
    if (expiry)
      g_source_remove(expiry);
  }
};
std::vector<std::shared_ptr<ArkOffer>> &arkOffers() {
  static std::vector<std::shared_ptr<ArkOffer>> all;
  return all;
}
// Off the bus, its lifetime's end no longer waited for.
void withdraw(ArkOffer *offer) {
  if (offer->object)
    g_dbus_connection_unregister_object(sessionBus(), offer->object);
  if (offer->expiry)
    g_source_remove(offer->expiry);
  offer->object = offer->expiry = 0;
  auto &all = arkOffers();
  all.erase(std::remove_if(all.begin(), all.end(), [&](const auto &each) { return each.get() == offer; }),
            all.end());
}

// This process's own drag (Qt's OwnSelection of a drag): its Copy's fields,
// the panel it came from, whether the right button made it; in Tree view
// the selected items hidden in collapsed folders (their count) and the shown
// ones, which No moves; what its own copies listed (its export, a drop here
// onto a folder on disk), shown again once it ends; whether a drop here
// listed nothing, and whether one was made here; Ark's request while it is
// offered.
struct OwnDrag : OwnFiles {
  ZpfGtkPanel *panel = nullptr;
  bool right = false, clean = true, droppedHere = false;
  int64_t hidden = 0;
  std::vector<std::string> shown, rows;
  std::shared_ptr<ArkOffer> ark;
};

void forgetDrag(gpointer own) {
  zpfBarrier([&] { delete static_cast<std::shared_ptr<OwnDrag> *>(own); });
}

// The own drag a content carries, none for another program's.
std::shared_ptr<OwnDrag> ownDrag(GdkContentProvider *content) {
  const auto *own =
      content
          ? static_cast<const std::shared_ptr<OwnDrag> *>(g_object_get_data(G_OBJECT(content), ownDragKey))
          : nullptr;
  return own ? *own : nullptr;
}

// Ark's extraction once its method has returned: what the copy lists shown
// again as it ends, as upstream's drag shows its copy's messages; the marks
// cleared after one that listed nothing, as upstream's KillSelection after
// its drag's copy, the drag's end having left them to it.
struct ArkJob {
  std::shared_ptr<ArkOffer> offer;
  std::string target;
};
gboolean arkExtract(gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    const std::unique_ptr<ArkJob> job(static_cast<ArkJob *>(data));
    const Running counted;
    --running;
    const auto &offer = *job->offer;
    ZpfGtkPanel *panel = windowOf(offer.panel) ? offer.panel : nullptr;
    GtkWindow *parent = panel ? panel->owner() : nullptr;
    std::vector<std::string> rows;
    int64_t result = ZPFM_OK;
    {
      const Busy guard;
      result = zpfRunTransfer(parent, offer.retained, offer.folder, cstrings(offer.names), nullptr,
                              job->target, ZPF_TARGET_OTHER_PANEL, false, ZPFM_TRANSFER_OWN_NAMES, &rows);
    }
    withdraw(job->offer.get());
    zpfShowDragMessages(parent, rows);
    panel = windowOf(offer.panel) ? offer.panel : nullptr;
    if (result == ZPFM_OK && rows.empty() && panel && panel->folder() && panel->path() == offer.folder) {
      zpf_display_clear(panel->folder(), panel->options().alternative);
      panel->marksChanged(-1);
    }
    return G_SOURCE_REMOVE;
  });
}

// The method of Ark's object: the folder taken (zpf_ark_request_take), the
// call answered, then the extraction; a refusal is the call's error.
void arkCalled(GDBusConnection *, const gchar *, const gchar *, const gchar *, const gchar *,
               GVariant *parameters, GDBusMethodInvocation *invocation, gpointer data) {
  zpfBarrier([&] {
    auto *offer = static_cast<ArkOffer *>(data);
    const gchar *destination = "";
    g_variant_get(parameters, "(&s)", &destination);
    char folder[PATH_MAX + 1] = {};
    const int64_t r = zpf_ark_request_take(&offer->request, busy ? 1 : 0, destination, folder, sizeof folder);
    if (r != ZPFM_OK) {
      const std::string why = r > 0 ? zpfCoreText(zpf_ark_refusal_text, r) : zpfEngineError(r);
      g_dbus_method_invocation_return_dbus_error(invocation,
                                                 r == ZPF_ARK_FOLDER
                                                     ? "org.freedesktop.DBus.Error.InvalidArgs"
                                                     : "org.freedesktop.DBus.Error.Failed",
                                                 why.c_str());
      return;
    }
    g_dbus_method_invocation_return_value(invocation, nullptr);
    for (const auto &each : arkOffers())
      if (each.get() == offer) {
        ++running;
        g_idle_add(arkExtract, new ArkJob{each, folder});
      }
  });
}

gboolean arkExpired(gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto *offer = static_cast<ArkOffer *>(data);
    offer->expiry = 0;
    withdraw(offer);
    return G_SOURCE_REMOVE;
  });
}

// Ark's object for own's items, on the session bus; NULL in compatibility
// mode, without the bus, or where it cannot be registered.
std::shared_ptr<ArkOffer> arkOffer(const OwnDrag &own) {
  // Its interface, as GDBus takes static introspection data (ref_count -1):
  // the one method, its folder a string.
  static GDBusArgInfo folderArg = {-1, const_cast<gchar *>("path"), const_cast<gchar *>("s"), nullptr};
  static GDBusArgInfo *methodArgs[] = {&folderArg, nullptr};
  static GDBusMethodInfo method = {-1, const_cast<gchar *>(ZPF_ARK_METHOD), methodArgs, nullptr, nullptr};
  static GDBusMethodInfo *methods[] = {&method, nullptr};
  static GDBusInterfaceInfo interface = {
      -1, const_cast<gchar *>(ZPF_ARK_INTERFACE), methods, nullptr, nullptr, nullptr};
  static const GDBusInterfaceVTable vtable = {arkCalled, nullptr, nullptr, {}};
  GDBusConnection *bus = zpf_archive_drag_compatibility() ? nullptr : sessionBus();
  if (!bus)
    return nullptr;
  auto offer = std::make_shared<ArkOffer>();
  if (zpf_ark_request_begin(&offer->request) != ZPFM_OK)
    return nullptr;
  offer->panel = own.panel;
  offer->folder = own.folder;
  offer->names = own.names;
  offer->retained = own.retained;
  offer->object = g_dbus_connection_register_object(bus, offer->request.path, &interface, &vtable,
                                                    offer.get(), nullptr, nullptr);
  if (!offer->object)
    return nullptr;
  offer->expiry = g_timeout_add(guint(ZPF_ARK_LIFETIME_MS), arkExpired, offer.get());
  arkOffers().push_back(offer);
  return offer;
}

// Another program's Ark drag dropped on a folder on disk: its method asked to
// extract there; a refusal said, as Qt's.
void arkAnswered(GObject *bus, GAsyncResult *result, gpointer data) {
  zpfBarrier([&] {
    --running;
    GError *error = nullptr;
    if (GVariant *reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(bus), result, &error))
      g_variant_unref(reply);
    if (!error)
      return;
    g_dbus_error_strip_remote_error(error);
    const std::string why = error->message;
    g_error_free(error);
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    zpfBox(windowOf(panel) ? panel->owner() : nullptr, zpfTr("Extract files"), why);
  });
}

// The drag's end, once: the content held until then.
struct DragWatch {
  DragWatch(ZpfGtkPanel *panel, GdkContentProvider *content) : panel{panel}, content{content} {}
  ZpfGtkPanel *panel;
  GdkContentProvider *content;
  bool ended = false;
  DragWatch(const DragWatch &) = delete;
  DragWatch &operator=(const DragWatch &) = delete;
  ~DragWatch() { g_object_unref(content); }
};
void dragWatchEnded(DragWatch *watch, bool dropped) {
  if (watch->ended)
    return;
  watch->ended = true;
  zpfDragEnded(watch->panel, watch->content, dropped);
}

// Whether every dragged item is on the target's volume
// (zpf_transfer_same_volume), worked out once while the drag moves over one
// target. ponytail: one entry for every drag, worked out afresh at the drop.
int64_t sameVolume(const std::vector<std::string> &paths, const std::string &target, bool made) {
  static std::vector<std::string> lastPaths;
  static std::string lastTarget;
  static int64_t last = 0;
  if (!made && !target.empty() && target == lastTarget && paths == lastPaths)
    return last;
  const std::vector<const char *> items = cstrings(paths);
  last = items.empty() ? 0 : zpf_transfer_same_volume(items.data(), int64_t(items.size()), target.c_str());
  lastPaths = paths;
  lastTarget = target;
  return last;
}

// Another program's files as a drop offers them (zpf_file_list_decode). False
// when they cannot be decoded, with the reason in the core's words (error
// NULL: not wanted).
bool droppedFiles(const ZpfGtkDropOffer &offer, std::vector<std::string> *paths, std::string *error) {
  const auto at = [&](int64_t format) -> const std::string * {
    const auto found = offer.formats.find(zpf_file_list_format(format));
    return found == offer.formats.end() ? nullptr : &found->second;
  };
  const std::string *uris = at(ZPF_FILE_LIST_URIS), *gnome = at(ZPF_FILE_LIST_GNOME),
                    *cut = at(ZPF_FILE_LIST_KDE_CUT);
  ZpfFileList *list = nullptr;
  if (const int64_t decoded =
          zpf_file_list_decode(uris ? uris->data() : nullptr, uris ? int64_t(uris->size()) : 0,
                               gnome ? gnome->data() : nullptr, gnome ? int64_t(gnome->size()) : 0,
                               cut ? cut->data() : nullptr, cut ? int64_t(cut->size()) : 0, &list);
      decoded != ZPFM_OK) {
    if (error)
      *error = decoded > 0 ? zpfCoreText(zpf_file_list_refusal_text, decoded) : zpfEngineError(decoded);
    return false;
  }
  for (int64_t i = 0; i < zpf_file_list_count(list); ++i)
    paths->emplace_back(zpf_file_list_path(list, i));
  zpf_file_list_free(list);
  return true;
}

void chosenItem(GSimpleAction *, GVariant *value, gpointer chosen) {
  zpfBarrier([&] { *static_cast<int64_t *>(chosen) = g_variant_get_int64(value); });
}
gboolean menuDone(gpointer loop) {
  return zpfBarrier([&]() -> gboolean {
    g_main_loop_quit(static_cast<GMainLoop *>(loop));
    return G_SOURCE_REMOVE;
  });
}
void menuClosed(GtkPopover *, gpointer loop) {
  // Its item's action may come once it has closed.
  zpfBarrier([&] { g_idle_add(menuDone, loop); });
}

// A right-button drag's menu at the drop (upstream's Drag_OnContextMenu): the
// items policy offers, in its order, then Cancel; a GtkPopoverMenu over on at
// x, y ("dropMenu"), or the probe's answer (seams.h's dropMenu). The item
// chosen (a ZPF_DROP_MENU_* bit), 0 for Cancel or the menu dismissed.
int64_t dropMenu(GtkWidget *on, double x, double y, int64_t policy) {
  GMenu *menu = g_menu_new(), *items = g_menu_new(), *cancel = g_menu_new();
  const auto add = [](GMenu *to, int64_t bit) {
    GMenuItem *entry = g_menu_item_new(zpfCoreText(zpf_transfer_drop_menu_text, bit).c_str(), nullptr);
    g_menu_item_set_action_and_target_value(entry, "drop.choose", g_variant_new_int64(bit));
    g_menu_append_item(to, entry);
    g_object_unref(entry);
  };
  for (const int64_t item :
       {ZPF_DROP_MENU_COPY, ZPF_DROP_MENU_MOVE, ZPF_DROP_MENU_COPY_TO, ZPF_DROP_MENU_ADD})
    if (policy & item)
      add(items, item);
  add(cancel, 0);
  g_menu_append_section(menu, nullptr, G_MENU_MODEL(items));
  g_menu_append_section(menu, nullptr, G_MENU_MODEL(cancel));
  g_object_unref(items);
  g_object_unref(cancel);
  int64_t chosen = 0;
  // A popover shows over a widget the display shows: none, Cancel.
  if ((!zpfGtkSeams().dropMenu || !zpfGtkSeams().dropMenu(G_MENU_MODEL(menu), &chosen)) &&
      gtk_widget_get_mapped(on)) {
    GSimpleActionGroup *group = g_simple_action_group_new();
    GSimpleAction *pickAction = g_simple_action_new("choose", G_VARIANT_TYPE_INT64);
    g_signal_connect(pickAction, "activate", G_CALLBACK(chosenItem), &chosen);
    g_action_map_add_action(G_ACTION_MAP(group), G_ACTION(pickAction));
    GMainLoop *loop = g_main_loop_new(nullptr, FALSE);
    GtkWidget *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
    gtk_widget_set_name(popover, "dropMenu");
    gtk_widget_insert_action_group(popover, "drop", G_ACTION_GROUP(group));
    gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
    gtk_widget_set_parent(popover, on);
    const GdkRectangle point{int(x), int(y), 1, 1};
    gtk_popover_set_pointing_to(GTK_POPOVER(popover), &point);
    g_signal_connect(popover, "closed", G_CALLBACK(menuClosed), loop);
    // The keyboard back where it was once the menu has gone, as upstream's
    // menu leaves it (Drag_OnContextMenu gives its window the focus, which
    // gives it to the panel's control that had it last, FM.cpp's
    // WM_SETFOCUS): GTK gives it to the row under the pointer as the menu
    // goes, in the list the drop is on. A list's row stands for its list,
    // which keeps its focused row however GTK reuses the row's widget.
    GtkRoot *root = gtk_widget_get_root(on);
    GtkWidget *focus = root ? gtk_root_get_focus(root) : nullptr, *before = nullptr;
    if (const DropWindow *w = focus && GTK_IS_WINDOW(root) ? windowOf(GTK_WINDOW(root)) : nullptr)
      for (ZpfGtkPanel *panel : w->panels)
        if (panel && gtk_widget_is_ancestor(focus, gtk_widget_get_parent(panel->list())))
          focus = panel->list();
    g_set_weak_pointer(&before, focus);
    gtk_popover_popup(GTK_POPOVER(popover));
    g_main_loop_run(loop);
    g_signal_handlers_disconnect_by_data(popover, loop);
    g_signal_handlers_disconnect_by_data(pickAction, &chosen);
    gtk_widget_unparent(popover);
    if (before && gtk_widget_get_mapped(before))
      gtk_widget_grab_focus(before);
    g_clear_weak_pointer(&before);
    g_main_loop_unref(loop);
    g_object_unref(pickAction);
    g_object_unref(group);
  }
  g_object_unref(menu);
  return chosen;
}

// A drop's Add to Archive once the drop has returned, as upstream's Add runs
// apart from the drop, so that the program the files came from is not held
// while the dialog is open; this process's drag holding items hidden in Tree
// view asks before Delete files after compression, No adding and deleting
// the shown ones.
struct DropAdd {
  ZpfGtkPanel *panel;
  std::vector<std::string> paths;
  std::string folder;
  std::shared_ptr<OwnDrag> held;
};
gboolean dropAdded(gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    const std::unique_ptr<DropAdd> add(static_cast<DropAdd *>(data));
    const Running counted;
    --running;
    DropWindow *w = windowOf(add->panel);
    if (!w)
      return G_SOURCE_REMOVE;
    GtkWindow *parent = add->panel->owner();
    {
      const Busy guard;
      zpfAddDropped(w->link, parent, add->paths, add->folder, [&](std::vector<std::string> *chosen) {
        const auto &held = add->held;
        if (!held || held->hidden <= 0)
          return true;
        const int said =
            zpfAsk(parent, zpfTr("Add to Archive"), zpfCoreText(zpf_tree_question_text, held->hidden),
                   {zpfTr("&Yes"), zpfTr("&No"), zpfTr("&Cancel")}, 2, 2, {}, nullptr, "hiddenItems");
        if (said == 2 || (said == 1 && held->shown.empty()))
          return false;
        if (said == 1) {
          chosen->clear();
          for (const auto &name : held->shown)
            chosen->push_back(joined(held->folder, name));
        }
        return true;
      });
    }
    std::string error;
    if (windowOf(add->panel) && add->panel->providerKind() == ZPFM_PROVIDER_FS &&
        !add->panel->refresh(&error) && !error.empty())
      zpfBox(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED), error);
    return G_SOURCE_REMOVE;
  });
}

// --- GDK's drops: the formats read once a drop is first seen

// What a drop target reads of another program's GdkDrop: the formats, read
// once at its first event; where the pointer was last, so that the drag is
// told once the reads end; the drops made meanwhile. The target the pointer
// was over is held weakly: one gone with its window while the reads ran
// (no leave told) is none.
struct DropRead {
  DropRead() { g_weak_ref_init(&over, nullptr); }
  ~DropRead() { g_weak_ref_clear(&over); }
  DropRead(const DropRead &) = delete;
  DropRead &operator=(const DropRead &) = delete;
  bool begun = false, done = false, dropped = false;
  std::map<std::string, std::string> formats;
  std::string failure;
  GWeakRef over;
  double x = 0, y = 0;
  std::vector<std::function<void()>> then;
};
void forgetRead(gpointer read) {
  zpfBarrier([&] { delete static_cast<DropRead *>(read); });
}
DropRead &dropRead(GdkDrop *drop) {
  auto *fresh = static_cast<DropRead *>(g_object_get_data(G_OBJECT(drop), dropReadKey));
  if (!fresh) {
    fresh = new DropRead;
    g_object_set_data_full(G_OBJECT(drop), dropReadKey, fresh, forgetRead);
  }
  return *fresh;
}

std::vector<const char *> dropTypes() {
  return {zpf_file_list_format(ZPF_FILE_LIST_URIS),
          zpf_file_list_format(ZPF_FILE_LIST_GNOME),
          zpf_file_list_format(ZPF_FILE_LIST_KDE_CUT),
          dragMark,
          ZPF_ARK_SERVICE_FORMAT,
          ZPF_ARK_PATH_FORMAT};
}

// The content of this process's drag a drop brings, NULL for another
// program's.
GdkContentProvider *ownContent(GdkDrop *drop) {
  GdkDrag *drag = gdk_drop_get_drag(drop);
  GdkContentProvider *content = drag ? gdk_drag_get_content(drag) : nullptr;
  return ownDrag(content) ? content : nullptr;
}

ZpfGtkDropOffer offerOf(GdkDrop *drop, const DropRead *read) {
  ZpfGtkDropOffer offer;
  offer.own = ownContent(drop);
  if (!offer.own && read)
    offer.formats = read->formats;
  offer.actions = gdk_drop_get_actions(drop);
  // The keys held, as Qt reads a drop event's modifiers.
  GdkDevice *keyboard = gdk_seat_get_keyboard(gdk_display_get_default_seat(gdk_drop_get_display(drop)));
  offer.keys = keyboard ? gdk_device_get_modifier_state(keyboard) : GdkModifierType(0);
  return offer;
}

// Where a target's point is: a panel's list or the rest of the panel, or the
// window outside the panels.
struct Where {
  ZpfGtkPanel *panel = nullptr;
  GtkWindow *window = nullptr;
  ZpfGtkDropArea area = ZpfGtkDropArea::Window;
  double x = 0, y = 0;
};
Where whereOn(GtkDropTargetAsync *target, double x, double y) {
  GtkWidget *on = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
  auto *panel = static_cast<ZpfGtkPanel *>(g_object_get_data(G_OBJECT(target), "zpf-panel"));
  Where where;
  if (!panel) {
    where.window = GTK_WINDOW(on);
    where.x = x;
    where.y = y;
    return where;
  }
  where.panel = panel;
  where.area = ZpfGtkDropArea::Panel;
  where.x = x;
  where.y = y;
  graphene_point_t at = GRAPHENE_POINT_INIT(float(x), float(y)), in{};
  if (windowOf(panel) && gtk_widget_compute_point(on, panel->list(), &at, &in) &&
      gtk_widget_contains(panel->list(), in.x, in.y)) {
    where.area = ZpfGtkDropArea::List;
    where.x = in.x;
    where.y = in.y;
  }
  return where;
}
GdkDragAction decide(const Where &where, const ZpfGtkDropOffer &offer, bool made) {
  return where.panel ? zpfDrop(where.panel, where.area, where.x, where.y, offer, made)
                     : zpfWindowDrop(where.window, where.x, where.y, offer, made);
}

// The drop made, once its formats are read: the action it was taken with,
// GDK told; a failed read said.
void dropFinished(GdkDrop *drop, const Where &where, const DropRead *read) {
  GdkDragAction action = GdkDragAction(0);
  if (read && !read->failure.empty()) {
    GtkWindow *parent = where.panel ? (windowOf(where.panel) ? where.panel->owner() : nullptr) : where.window;
    zpfBox(parent, zpfTr("Drag files"), read->failure);
  } else {
    action = decide(where, offerOf(drop, read), true);
  }
  gdk_drop_finish(drop, action);
}

// The reads of a drop's formats, begun once; as they end the drag is told
// what the pointer's place takes, and each drop made meanwhile goes on.
void beginRead(GdkDrop *drop, DropRead &read) {
  if (read.begun)
    return;
  read.begun = true;
  ++running;
  readFormats(new Reading(G_OBJECT(drop), dropTypes(), [](Reading &done) {
    --running;
    GdkDrop *dropping = GDK_DROP(done.source);
    DropRead &read = dropRead(dropping);
    for (size_t i = 0; i < done.types.size(); ++i)
      if (done.got[i])
        read.formats[done.types[i]] = done.bytes[i];
    read.failure = done.failure;
    read.done = true;
    if (GObject *over = G_OBJECT(g_weak_ref_get(&read.over))) {
      if (!read.dropped) {
        const GdkDragAction action = read.failure.empty()
                                         ? decide(whereOn(GTK_DROP_TARGET_ASYNC(over), read.x, read.y),
                                                  offerOf(dropping, &read), false)
                                         : GdkDragAction(0);
        gdk_drop_status(dropping, action, action);
      }
      g_object_unref(over);
    }
    auto then = std::move(read.then);
    read.then.clear();
    for (const auto &next : then)
      next();
  }));
}

GdkDragAction dropMoved(GtkDropTargetAsync *target, GdkDrop *drop, double x, double y, gpointer) {
  return zpfBarrier([&]() -> GdkDragAction {
    const Where where = whereOn(target, x, y);
    if (ownContent(drop))
      return decide(where, offerOf(drop, nullptr), false);
    DropRead &read = dropRead(drop);
    g_weak_ref_set(&read.over, target);
    read.x = x;
    read.y = y;
    if (read.done)
      return read.failure.empty() ? decide(where, offerOf(drop, &read), false) : GdkDragAction(0);
    beginRead(drop, read);
    return GdkDragAction(0);
  });
}

void dropLeft(GtkDropTargetAsync *target, GdkDrop *drop, gpointer) {
  zpfBarrier([&] {
    auto *read = static_cast<DropRead *>(g_object_get_data(G_OBJECT(drop), dropReadKey));
    if (GObject *over = read ? G_OBJECT(g_weak_ref_get(&read->over)) : nullptr) {
      if (over == G_OBJECT(target))
        g_weak_ref_set(&read->over, nullptr);
      g_object_unref(over);
    }
  });
}

gboolean dropMade(GtkDropTargetAsync *target, GdkDrop *drop, double x, double y, gpointer) {
  return zpfBarrier([&]() -> gboolean {
    const Where where = whereOn(target, x, y);
    if (ownContent(drop)) {
      dropFinished(drop, where, nullptr);
      return TRUE;
    }
    DropRead &read = dropRead(drop);
    g_weak_ref_set(&read.over, nullptr);
    read.dropped = true;
    ++running;
    g_object_ref(drop);
    read.then.push_back([drop, where] {
      const std::unique_ptr<GdkDrop, decltype(&g_object_unref)> held(drop, g_object_unref);
      --running;
      dropFinished(drop, where, &dropRead(drop));
    });
    if (!read.done) {
      beginRead(drop, read);
    } else {
      auto then = std::move(read.then);
      read.then.clear();
      for (const auto &next : then)
        next();
    }
    return TRUE;
  });
}

// A drop target on on, for panel's drops (NULL: the window's).
void addTarget(GtkWidget *on, ZpfGtkPanel *panel) {
  std::vector<const char *> types = dropTypes();
  GtkDropTargetAsync *target =
      gtk_drop_target_async_new(gdk_content_formats_new(types.data(), guint(types.size())),
                                GdkDragAction(GDK_ACTION_COPY | GDK_ACTION_MOVE));
  gpointer whose = panel;
  g_object_set_data(G_OBJECT(target), "zpf-panel", whose);
  g_signal_connect(target, "drag-enter", G_CALLBACK(dropMoved), nullptr);
  g_signal_connect(target, "drag-motion", G_CALLBACK(dropMoved), nullptr);
  g_signal_connect(target, "drag-leave", G_CALLBACK(dropLeft), nullptr);
  g_signal_connect(target, "drop", G_CALLBACK(dropMade), nullptr);
  gtk_widget_add_controller(on, GTK_EVENT_CONTROLLER(target));
}

} // namespace

void zpfAcceptDrops(GtkWindow *window, const ZpfEngineLink *link, ZpfGtkPanel *panel, ZpfGtkPanel *second,
                    std::function<int()> active, std::function<bool()> two) {
  zpfForgetDrops(window);
  dropWindows().push_back(std::make_unique<DropWindow>(
      DropWindow{window, link, {panel, second}, std::move(active), std::move(two)}));
  for (ZpfGtkPanel *each : {panel, second})
    if (each)
      addTarget(each->widget(), each);
  addTarget(GTK_WIDGET(window), nullptr);
}

void zpfForgetDrops(GtkWindow *window) {
  auto &all = dropWindows();
  all.erase(std::remove_if(all.begin(), all.end(), [&](const auto &each) { return each->window == window; }),
            all.end());
}

int zpfDropsRunning() {
  return running;
}

GdkContentProvider *zpfDragContent(ZpfGtkPanel *panel, bool right, GdkDragAction *actions) {
  *actions = GdkDragAction(0);
  ZpfmFolder *shown = panel->folder();
  int64_t reason = 2, detail = 0;
  if (busy || !windowOf(panel) || !shown)
    return nullptr;
  GtkWindow *parent = panel->owner();
  const std::string title = zpfTr("Drag files");
  // A gate that cannot be read, out of memory included, makes no drag, said;
  // one that refuses it makes none, unsaid.
  if (const int64_t gated = zpf_command_gate("IDM_EDIT_COPY", shown, ZPFM_CMD_WIRED, &reason, &detail);
      gated != ZPFM_OK || reason != 0) {
    if (gated != ZPFM_OK)
      zpfBox(parent, title, zpfEngineError(gated));
    return nullptr;
  }
  auto own = std::make_shared<OwnDrag>();
  OwnDrag &made = *own;
  made.folder = panel->path();
  made.retained = panel->identity();
  made.panel = panel;
  made.right = right;
  std::string why;
  // Names that cannot be read drag nothing, said.
  std::vector<std::string> operated;
  if (const int64_t read = panel->selectedNames(ZPFM_SEL_OPERATED, &operated); read != ZPFM_OK) {
    zpfBox(parent, title, zpfEngineError(read));
    return nullptr;
  }
  if (!topmost(operated, &own->names, &why)) {
    zpfBox(parent, title, why);
    return nullptr;
  }
  if (own->names.empty())
    return nullptr;
  if (panel->inspection() && !own->retained) {
    zpfBox(parent, title, zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
    return nullptr;
  }
  // A check that fails is said, not as "changed".
  if (const int64_t checked = own->check(); checked != ZPFM_OK) {
    zpfBox(parent, title,
           checked == ZPFM_ERR_CHANGED ? zpfFrontendText(ZPF_FRONTEND_TEXT_SOURCE_CHANGED)
                                       : zpfEngineError(checked));
    return nullptr;
  }
  // The panel's provider, which decides what the drag takes and what it can
  // do: one that cannot be read makes no drag, said.
  int64_t provider = ZPFM_OK;
  const bool fs = panel->providerKind(&provider) == ZPFM_PROVIDER_FS;
  if (provider != ZPFM_OK) {
    zpfBox(parent, title, zpfEngineError(provider));
    return nullptr;
  }
  // A special file is kept, as the core keeps it, for the copy to list and
  // leave out.
  for (const auto &name : fs ? own->names : std::vector<std::string>())
    if (!sourcesChecked({joined(own->folder, name)}, &why)) {
      zpfBox(parent, title, why);
      return nullptr;
    }
  // Tree view: whether a move of it asks about hidden items when it is
  // dropped (on disk, where a drag can move); one that cannot be read is no
  // answer that none are hidden: no drag, said.
  if (const int64_t asked = fs ? zpf_tree_question(shown, "ZPF_DROP_MOVE", &own->hidden) : ZPFM_OK;
      asked != ZPFM_OK) {
    zpfBox(parent, title, zpfEngineError(asked));
    return nullptr;
  }
  if (own->hidden > 0) {
    if (const int64_t read = panel->selectedNames(ZPF_SEL_OPERATED_SHOWN, &operated); read != ZPFM_OK) {
      zpfBox(parent, title, zpfEngineError(read));
      return nullptr;
    }
    if (!topmost(operated, &own->shown, &why)) {
      zpfBox(parent, title, why);
      return nullptr;
    }
  }
  std::vector<GdkContentProvider *> parts;
  std::string folder = own->folder;
  std::unique_ptr<ZpfGtkScratchItem> stage;
  if (own->retained && (own->ark = arkOffer(*own))) {
    parts.push_back(bytesContent(ZPF_ARK_SERVICE_FORMAT, g_dbus_connection_get_unique_name(sessionBus())));
    parts.push_back(bytesContent(ZPF_ARK_PATH_FORMAT, own->ark->request.path));
  } else if (own->retained) {
    // Exported before the drag goes on (G-14), kept for the receiver.
    const Busy guard;
    stage = std::make_unique<ZpfGtkScratchItem>(ZPF_SCRATCH_EXPORTS);
    // As upstream's drag says it (PanelDrag.cpp), and why.
    if (stage->path.empty()) {
      zpfBox(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_APP_TITLE),
             zpfTr("Can't create temp folder") + "\n" + stage->error);
      return nullptr;
    }
    // As upstream's drop takes what its copy made, an export that failed or
    // left items out goes on with what it made (its window has listed the
    // rest), as a deferred extraction does; one that was cancelled ends, and
    // so does one that ran out of memory, which its window has said: out of
    // memory ends the operation, where upstream's drop takes what was made.
    if (const int64_t exported =
            zpfRunTransfer(parent, own->retained, own->folder, cstrings(own->names), nullptr, stage->path,
                           ZPF_TARGET_OTHER_PANEL, false, 0, &own->rows);
        exported == ZPFM_ERR_ABORTED || exported == ZPFM_ERR_NO_MEM) {
      discard(parent, *stage, title);
      return nullptr;
    }
    folder = stage->path;
  }
  std::vector<std::string> paths;
  for (const auto &name : own->ark ? std::vector<std::string>() : own->names) {
    // An archive's item where the export wrote it (a '/' inside a name as
    // '_'). A written name that cannot be made, out of memory included, ends
    // the export, said: no other path stands for the item.
    std::string written;
    if (const int64_t named = stage ? panel->writtenName(name, &written) : ZPFM_OK; named != ZPFM_OK) {
      zpfBox(parent, title, zpfEngineError(named));
      discard(parent, *stage, title);
      return nullptr;
    }
    const std::string path = joined(folder, stage ? written : name);
    // One the export did not make is left out; one that cannot be examined
    // goes to the receiver, which says why.
    const zpf::os::Presence there = stage ? zpf::os::presence(path.c_str(), false) : zpf::os::Presence{};
    if (there.kind == zpf::os::Presence::Failed && there.error == ENOMEM)
      throw std::bad_alloc();
    if (there.kind != zpf::os::Presence::Absent)
      paths.push_back(path);
  }
  if (!own->ark && paths.empty()) {
    if (stage)
      discard(parent, *stage, title);
    return nullptr;
  }
  if (!paths.empty())
    parts.push_back(zpfFileListContent(paths, false));
  parts.push_back(bytesContent(dragMark, right ? "right" : "left"));
  GdkContentProvider *content = gdk_content_provider_new_union(parts.data(), parts.size());
  g_object_set_data_full(G_OBJECT(content), ownDragKey, new std::shared_ptr<OwnDrag>(own), forgetDrag);
  // File managers move themselves: the source never deletes. Hidden items
  // (Tree view) go to other programs as a copy: they would move them without
  // the question.
  *actions = GdkDragAction(fs && own->hidden <= 0 ? GDK_ACTION_COPY | GDK_ACTION_MOVE : GDK_ACTION_COPY);
  return content;
}

void zpfDragBegun(ZpfGtkPanel *panel, GdkDrag *drag) {
  GdkContentProvider *content = gdk_drag_get_content(drag);
  if (!ownDrag(content))
    return;
  auto *watch = new DragWatch(panel, GDK_CONTENT_PROVIDER(g_object_ref(content)));
  g_signal_connect_data(
      drag, "dnd-finished", G_CALLBACK(+[](GdkDrag *, gpointer data) {
        zpfBarrier([&] { dragWatchEnded(static_cast<DragWatch *>(data), true); });
      }),
      watch, +[](gpointer data, GClosure *) { zpfBarrier([&] { delete static_cast<DragWatch *>(data); }); },
      GConnectFlags(0));
  g_signal_connect(drag, "cancel", G_CALLBACK(+[](GdkDrag *, GdkDragCancelReason, gpointer data) {
                     zpfBarrier([&] { dragWatchEnded(static_cast<DragWatch *>(data), false); });
                   }),
                   watch);
}

void zpfDragEnded(ZpfGtkPanel *panel, GdkContentProvider *content, bool dropped) {
  const auto own = ownDrag(content);
  if (!own)
    return;
  // A request no one asked for goes: a drag that dropped nothing, or one
  // this process took itself.
  if (own->ark && (!dropped || own->droppedHere) && !own->ark->request.used)
    withdraw(own->ark.get());
  DropWindow *w = windowOf(panel);
  if (!w)
    return;
  GtkWindow *parent = panel->owner();
  // The drag's end as the core plans it (ZPF_DRAG_END): after a drop that
  // went through and listed nothing, the drag's own copy (its export)
  // included, upstream clears the marks of the panel the drag came from. An
  // archive's items another program asks for once the drag has ended leave
  // them to that copy.
  if (ZpfmFolder *shown = panel->folder()) {
    const int64_t ended =
        (dropped ? ZPF_DRAG_END_DROPPED : 0) | (own->ark && !own->droppedHere ? ZPF_DRAG_END_PENDING : 0) |
        (own->clean ? ZPF_DRAG_END_CLEAN : 0) | (own->rows.empty() ? 0 : ZPF_DRAG_END_LISTED) |
        (panel->path() == own->folder ? ZPF_DRAG_END_SAME : 0);
    const ZpfPlanInput input{
        indexOf(*w, panel), nullptr, nullptr, ended, nullptr, nullptr, ZPFM_OK, nullptr, 0};
    zpfFollowPlan(
        parent, zpfTr("Drag files"), "ZPF_DRAG_END", input,
        [&](const ZpfPlanStep &, std::string &, bool &) -> int64_t {
          if (panel->folder() != shown)
            return ZPFM_OK;
          const int64_t cleared = zpf_display_clear(shown, panel->options().alternative);
          panel->marksChanged(-1);
          return cleared;
        },
        [](const ZpfPlanStep &) {});
  }
  // As upstream's (PanelDrag.cpp): what the drag's own copy listed is shown
  // again in "Diagnostic messages" once the drag ends.
  zpfShowDragMessages(parent, own->rows);
}

GdkDragAction zpfDrop(ZpfGtkPanel *panel, ZpfGtkDropArea area, double x, double y,
                      const ZpfGtkDropOffer &offer, bool made) {
  const GdkDragAction refuse = GdkDragAction(0);
  DropWindow *w = windowOf(panel);
  ZpfmFolder *shown = w ? panel->folder() : nullptr;
  if (!shown)
    return refuse;
  const auto own = ownDrag(offer.own);
  // A panel whose provider cannot be read, out of memory included, takes no
  // drop, which would go to it as a folder on disk: quietly while the drag
  // moves, said once it is made.
  int64_t provider = ZPFM_OK;
  const int64_t kind = panel->providerKind(&provider);
  if (provider != ZPFM_OK) {
    if (made)
      zpfBox(panel->owner(), zpfTr("Drag files"), zpfEngineError(provider));
    return refuse;
  }
  const bool archive = kind == ZPFM_PROVIDER_ARCHIVE_ROOT || kind == ZPFM_PROVIDER_ARCHIVE_INSIDE;
  const bool volumes = kind == ZPFM_PROVIDER_VOLUMES;
  const auto identity = panel->identity();
  // Over a folder's row on disk, or a volume's (upstream's highlighted
  // folder or drive); an archive takes a drop into its current folder.
  const int64_t row = area == ZpfGtkDropArea::List ? panel->rowAt(x, y) : -1;
  const int64_t item = row >= 0 ? panel->itemAt(guint(row)) : -1;
  int64_t read = ZPFM_OK;
  const bool folderRow = !archive && item >= 0 && (volumes || panel->itemIsFolder(item, &read));
  // The row's folder by its name: one whose name or folder cannot be read
  // takes no drop, which would go to the panel's folder instead; said once
  // it is made.
  std::string target, rowName;
  if (read == ZPFM_OK && folderRow)
    read = panel->itemName(item, &rowName);
  if (read != ZPFM_OK) {
    if (made)
      zpfBox(panel->owner(), zpfTr("Drag files"), zpfEngineError(read));
    return refuse;
  }
  if (volumes && folderRow)
    target = rowName;
  else if (!volumes && !(panel->inspection() && !identity))
    target = folderRow ? joined(panel->path(), rowName) : panel->path();
  const auto has = [&](const char *format) {
    return offer.formats.count(format) != 0;
  };
  const auto bytes = [&](const char *format) {
    const auto found = offer.formats.find(format);
    return found == offer.formats.end() ? std::string() : found->second;
  };
  // Another program's archive drag (KDE's Ark protocol, or another 7zpfm
  // window's) extracts there, onto a folder on disk only; this process's own
  // drag is taken from its source.
  if (!own && has(ZPF_ARK_SERVICE_FORMAT) && has(ZPF_ARK_PATH_FORMAT)) {
    const std::string service = bytes(ZPF_ARK_SERVICE_FORMAT), object = bytes(ZPF_ARK_PATH_FORMAT);
    if (busy || target.empty() || archive || area == ZpfGtkDropArea::Window ||
        !(offer.actions & GDK_ACTION_COPY) || !g_dbus_is_name(service.c_str()) ||
        !g_variant_is_object_path(object.c_str()) || !g_utf8_validate(target.c_str(), -1, nullptr) ||
        !sessionBus())
      return refuse;
    if (made) {
      ++running;
      gpointer asking = panel;
      g_dbus_connection_call(sessionBus(), service.c_str(), object.c_str(), ZPF_ARK_INTERFACE, ZPF_ARK_METHOD,
                             g_variant_new("(s)", target.c_str()), nullptr, G_DBUS_CALL_FLAGS_NONE, -1,
                             nullptr, arkAnswered, asking);
    }
    return GDK_ACTION_COPY;
  }
  // The dragged files: this process's own drag needs no decoding. Another
  // program's that cannot be decoded, out of memory included, take no drop:
  // quietly while the drag moves, said once it is made, as Paste says its
  // own. Their check (zpf_transfer_sources_check) is kept for a copy or a
  // move (below).
  std::vector<std::string> paths;
  std::string refusal;
  bool checked = true;
  if (own) {
    // A check that fails takes the drag: the drop's plan checks it again
    // (ZPF_DROP_PLAN_SOURCE) and says why.
    if (own->check() == ZPFM_ERR_CHANGED)
      return refuse;
    for (const auto &name : own->names)
      paths.push_back(joined(own->folder, name));
  } else if (std::string why; !droppedFiles(offer, &paths, made ? &why : nullptr)) {
    if (made)
      zpfBox(panel->owner(), zpfTr("Drag files"), why);
    return refuse;
  } else
    checked = sourcesChecked(paths, made ? &refusal : nullptr);
  if (busy)
    return refuse;
  // Whether the archive shown takes items (an inspection with no identity, or
  // one whose format or state cannot change, does not). A state that cannot
  // be read, out of memory included, takes none either: quietly while the
  // drag moves, said once the drop is made; an archive changed since it was
  // opened, or a view that is none, is refused unsaid, as before.
  int64_t caps = 0, state = 0;
  const int64_t written =
      archive && !target.empty() && identity ? zpf_archive_write_state(shown, &caps, &state) : ZPFM_OK;
  const bool takes =
      !archive ||
      (!target.empty() && !(identity && !(written == ZPFM_OK && (caps & ZPF_OPERATION_MUTATION_ADD))));
  const int64_t unread = written == ZPFM_ERR_CHANGED || written == ZPFM_ERR_NOT_SUPPORTED ? ZPFM_OK : written;
  // As upstream decides a drop (zpf_transfer_drop): another program's files
  // onto a folder on disk, and any drop on the window, make an archive; a
  // 7zpfm drag (another window's too) is copied or moved, Ctrl copying, Shift
  // moving, both or Alt alone refusing (a link); with no key, items on the
  // target's volume move, others are copied; onto an archive always a copy
  // into its current folder, asked first; a drag made with the right button
  // offers upstream's menu; the panel the drag came from takes none, but on
  // the window outside the panels.
  const bool marked = has(dragMark);
  const bool right = own ? own->right : marked && bytes(dragMark) == "right";
  // A drag of this process's own holding hidden items is offered as a copy
  // only, which other programs take; this process may still move it, asking
  // first (the drop plan's Tree view question). GDK is told a copy.
  const bool hiddenMove = own && own->hidden > 0;
  ZpfDropRequest request{sizeof(request),
                         archive   ? ZPF_DROP_ON_ARCHIVE
                         : volumes ? ZPF_DROP_ON_VOLUMES
                                   : ZPF_DROP_ON_FOLDER,
                         area == ZpfGtkDropArea::Window ? 1 : 0,
                         folderRow ? 1 : 0,
                         own || marked ? 1 : 0,
                         right ? 1 : 0,
                         zpf_transfer_drop_key((offer.keys & GDK_CONTROL_MASK) ? 1 : 0,
                                               (offer.keys & GDK_SHIFT_MASK) ? 1 : 0,
                                               (offer.keys & GDK_ALT_MASK) ? 1 : 0),
                         ((offer.actions & GDK_ACTION_COPY) ? ZPF_DROP_ALLOW_COPY : 0) |
                             ((offer.actions & GDK_ACTION_MOVE) || hiddenMove ? ZPF_DROP_ALLOW_MOVE : 0),
                         0,
                         own && own->panel == panel ? 1 : 0};
  if (!archive && !target.empty() && area != ZpfGtkDropArea::Window)
    request.same_volume = sameVolume(paths, target, made);
  // ZPF: upstream asks to copy into an archive it cannot change and then
  // fails: such an archive takes no copy, refused as the pointer enters; a
  // drop on the window over it still makes an archive.
  const auto refused = [](int64_t policy, bool takes) {
    return policy < 0 || (policy & ZPF_DROP_REFUSE) ||
           (!takes &&
            ((policy & ZPF_DROP_CONFIRM) || ((policy & ZPF_DROP_MENU) && (policy & ZPF_DROP_MENU_COPY_TO))));
  };
  int64_t policy = zpf_transfer_drop(&request);
  if (refused(policy, takes)) {
    // Refused for the state that could not be read alone: said once made.
    if (made && unread != ZPFM_OK && !refused(policy, true))
      zpfBox(panel->owner(), zpfTr("Drag files"), zpfEngineError(unread));
    return refuse;
  }
  // Another program's files that fail the core's check take no copy or move:
  // quietly while the drag moves, said once it is made. A drop that makes an
  // archive leaves their names to Add's run, as upstream's 7zG; the right
  // button's menu is offered, and its Copy or Move checks them once chosen.
  const auto unchecked = [&checked](int64_t policy) {
    return !checked && !(policy & (ZPF_DROP_ADD | ZPF_DROP_MENU));
  };
  if (unchecked(policy)) {
    if (made)
      zpfBox(panel->owner(), zpfTr("Drag files"), refusal);
    return refuse;
  }
  if (!made)
    return (policy & ZPF_DROP_MOVE) && !hiddenMove ? GDK_ACTION_MOVE : GDK_ACTION_COPY;
  GtkWindow *parent = panel->owner();
  if (policy & ZPF_DROP_MENU) {
    // Where the drop was made.
    GtkWidget *on = area == ZpfGtkDropArea::List     ? panel->list()
                    : area == ZpfGtkDropArea::Window ? GTK_WIDGET(parent)
                                                     : panel->widget();
    const int64_t chosen = dropMenu(on, x, y, policy);
    policy = zpf_transfer_drop_choice(&request, chosen);
    if (chosen && refused(policy, takes))
      return refuse;
    if (chosen && unchecked(policy)) {
      zpfBox(parent, zpfTr("Drag files"), refusal);
      return refuse;
    }
  }
  // A copy or a move needs the engine's transfer, and an archive's view its
  // identity (an inspection has none).
  if (!(policy & (ZPF_DROP_ADD | ZPF_DROP_REFUSE)) &&
      ((panel->inspection() && !identity) || !w->link || !(w->link->caps & ZPFM_CAP_TRANSFER)))
    return refuse;
  // What follows the decision is the core's plan (ZPF_DROP): this process's
  // drag from its source (the panel it came from), its archive items
  // exported for Add, the questions, the copy or move, and whether the drop
  // is taken.
  const std::string title = zpfTr("Drag files");
  const std::vector<const char *> items = cstrings(own ? own->names : paths);
  const auto destination = target == panel->path() ? identity : nullptr;
  ZpfGtkPanel *source = own && windowOf(own->panel) ? own->panel : nullptr;
  // A drag onto a folder on disk is copied by its source in upstream's, which
  // shows the copy's rows again in "Diagnostic messages" once the drag ends
  // (PanelDrag.cpp, CopyTo with its Messages); into an archive the target
  // copies, without them.
  std::vector<std::string> *rows = own && !archive ? &own->rows : nullptr;
  bool taken = false, moved = false, adding = false, ownItems = false;
  std::vector<std::string> added;
  std::string addFolder;
  std::unique_ptr<ZpfGtkScratchItem> stage;
  {
    const Busy guard;
    const Running counted;
    const ZpfPlanInput input{indexOf(*w, panel),
                             shown,
                             source ? source->folder() : nullptr,
                             own ? ZPF_DROP_PLAN_OWN : 0,
                             target.c_str(),
                             nullptr,
                             policy,
                             items.data(),
                             int64_t(items.size())};
    zpfFollowPlan(
        parent, title, "ZPF_DROP", input,
        [&](const ZpfPlanStep &step, std::string &given, bool &gave) -> int64_t {
          if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_DROP_PLAN_HIDDEN)) {
            const int said =
                zpfAsk(parent, step.title, step.text, {zpfTr("&Yes"), zpfTr("&No"), zpfTr("&Cancel")}, 2, 2,
                       {}, nullptr, "hiddenItems");
            return said == 0 ? ZPF_PLAN_YES : said == 1 ? ZPF_PLAN_NO : ZPF_PLAN_CANCEL;
          }
          if (step.kind == ZPF_PLAN_QUESTION && step.what == ZPF_PLAN_ASK_YES_NO_CANCEL) {
            const int said =
                zpfAsk(parent, step.title, step.text, {zpfTr("&Yes"), zpfTr("&No"), zpfTr("&Cancel")}, 0, 2);
            return said == 0 ? ZPF_PLAN_YES : said == 1 ? ZPF_PLAN_NO : ZPF_PLAN_CANCEL;
          }
          if (step.kind == ZPF_PLAN_QUESTION) {
            zpfBox(parent, step.title, step.text);
            return ZPF_PLAN_OK;
          }
          const std::vector<const char *> run(step.items, step.items + step.count);
          switch (step.what) {
          case ZPF_DROP_PLAN_TAKE:
            // Cancel in the drop menu, Add's files, a copy or move made: the
            // drop is made here, and the drag's end knows it.
            taken = true;
            moved = (step.flags & ZPF_DROP_PLAN_MOVED) != 0;
            if (own)
              own->droppedHere = true;
            return ZPFM_OK;
          case ZPF_DROP_PLAN_STAGE:
            stage = std::make_unique<ZpfGtkScratchItem>(ZPF_SCRATCH_EXPORTS);
            given = stage->path.empty() ? stage->error : stage->path;
            gave = true;
            return stage->path.empty() ? ZPFM_ERR_WRITE : ZPFM_OK;
          case ZPF_DROP_PLAN_EXPORT:
            // This process's archive items alone are exported.
            return own ? zpfRunTransfer(parent, own->retained, own->folder, run, nullptr, step.name,
                                        ZPF_TARGET_OTHER_PANEL, false)
                       : ZPFM_ERR_INVALID_ARG;
          case ZPF_DROP_PLAN_DISCARD:
            if (!stage || stage->remove())
              return ZPFM_OK;
            given = stage->error;
            gave = true;
            return ZPFM_ERR_WRITE;
          case ZPF_DROP_PLAN_ADD:
            // The export is kept, as a drag's, until Delete Temporary Files:
            // an archive made inside it is never removed with it.
            adding = true;
            added.assign(step.items, step.items + step.count);
            addFolder = step.path;
            ownItems = (step.flags & ZPF_DROP_PLAN_OWN) != 0;
            return ZPFM_OK;
          case ZPF_DROP_PLAN_SOURCE:
            return own ? own->check() : ZPFM_ERR_CHANGED;
          default: {
            // A move is used once, before anything runs.
            const bool move = (step.flags & ZPF_DROP_PLAN_MOVE) != 0;
            if (own && move)
              own->consumed = true;
            const int64_t result =
                zpfRunTransfer(parent, own ? own->retained : nullptr, own ? own->folder : std::string(), run,
                               destination, step.path, ZPF_TARGET_OTHER_PANEL, move, 0, rows);
            if (own) {
              own->clean = result == ZPFM_OK;
              own->droppedHere = true;
            }
            return result;
          }
          }
        },
        [&](const ZpfPlanStep &) {
          if (!windowOf(panel))
            return;
          // Into an archive's view the keyboard goes to its list, the add
          // made or not, as upstream's CopyFromNoAsk leaves it
          // (SetFocusToList): taken before the rows change, which keep it
          // there, GTK's focused row following the panel's.
          if (archive)
            gtk_widget_grab_focus(panel->list());
          // Listed again unless it has since shown another folder: an
          // archive's view only once the archive has changed.
          if (panel->folder() != shown || panel->identity() != identity)
            return;
          if (identity && zpf_operation_identity_check(identity.get()) != ZPFM_ERR_CHANGED)
            return;
          std::string error;
          if (!panel->refresh(&error) && !error.empty())
            zpfBox(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED), error);
        });
  }
  if (!taken)
    return refuse;
  if (adding) {
    ++running;
    g_idle_add(dropAdded, new DropAdd{panel, added, addFolder, ownItems ? own : nullptr});
  }
  // A move the target made is told as one: the source deletes nothing; a
  // drag of hidden items, offered as a copy, is told a copy. Otherwise a
  // copy, or, when the source offers none, a move the target made.
  return moved && !hiddenMove                ? GDK_ACTION_MOVE
         : (offer.actions & GDK_ACTION_COPY) ? GDK_ACTION_COPY
                                             : GDK_ACTION_MOVE;
}

GdkDragAction zpfWindowDrop(GtkWindow *window, double x, double y, const ZpfGtkDropOffer &offer, bool made) {
  DropWindow *w = windowOf(window);
  if (!w)
    return GdkDragAction(0);
  const auto own = ownDrag(offer.own);
  int64_t source = ZPF_DROP_NO_PANEL;
  for (int64_t i = 0; i < 2; ++i)
    if (own && own->panel && own->panel == w->panels[size_t(i)])
      source = i;
  const bool two = w->panels[1] && w->two && w->two();
  const int64_t i = zpf_transfer_drop_panel(w->active ? w->active() : 0, source, two ? 1 : 0);
  if (i < 0 || i > 1 || !w->panels[size_t(i)])
    return GdkDragAction(0);
  return zpfDrop(w->panels[size_t(i)], ZpfGtkDropArea::Window, x, y, offer, made);
}
