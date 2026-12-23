// The File menu's changes to the panel's items, as Qt's mutation.cpp,
// delete.cpp, archive_edit.cpp and link_dialog.cpp: Delete (an archive's, the
// Trash or for good), Rename, Create Folder and Create File, Comment and
// Link.
#include "operations.h"

#include "../../abi/archive/zpfm_operation_mutation.h"
#include "../../abi/link/zpfm_link.h"
#include "../../abi/linux/zpfm_linux_trash.h"
#include "../../abi/mutate/zpfm_mutate_path.h"
#include "../../abi/trash/zpfm_trash.h"
#include "localisation.h"
#include "menu_bar.h"
#include "message.h"
#include "panel.h"
#include "progress_window.h"
#include "seams.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>

namespace {
// A field's whole text, a NUL too, as its buffer holds it; whether it holds
// none.
bool fieldText(GtkWidget *entry, std::string &out) {
  GtkEntryBuffer *buffer = gtk_entry_get_buffer(GTK_ENTRY(entry));
  out.assign(gtk_entry_buffer_get_text(buffer), gtk_entry_buffer_get_bytes(buffer));
  return out.find('\0') == std::string::npos;
}

// A change on disk that failed, said once, titled and worded as upstream's
// (zpf_mutate_failure_text).
void failedChange(GtkWindow *parent, int64_t operation, const char *item, int64_t result, int64_t error) {
  zpfBox(parent, zpfCoreText(zpf_mutate_failure_text, operation, item, result, error, int64_t(0)),
         zpfCoreText(zpf_mutate_failure_text, operation, item, result, error, int64_t(1)));
}

// The panel listed again after a change, as it lists it: unless it has since
// shown another folder; a refresh that fails is said in a box titled title.
void relisted(GtkWindow *parent, ZpfGtkPanel *panel, ZpfmFolder *shown, const ZpfGtkPanel::Identity &view,
              const std::string &title, const std::string &focus = {}, bool created = false) {
  std::string error;
  if (panel->folder() == shown && panel->identity() == view && !panel->refresh(&error, focus, created) &&
      !error.empty())
    zpfBox(parent, title, error);
}

// One change on a worker in its window, as Qt's archive_edit.cpp runs each:
// the window's status its title, its item name.
int64_t runChange(ZpfGtkProgress &window, const std::string &name,
                  const std::function<int64_t(const ZpfmUpdateCallbacks *)> &change) {
  ZpfWorkerState state;
  const ZpfmUpdateCallbacks events{
      sizeof(events),
      {sizeof(ZpfmReadCallbacks), &state, ZpfWorkerState::progress, ZpfWorkerState::password},
      ZpfWorkerState::operationEvent};
  state.gui = &window;
  return zpfRunWorker(
      window, state, [&] { return state.result = change(&events); },
      [&](int64_t active) { window.update(state.snapshot(active), window.title(), name); },
      [&](int64_t) { state.report(window); });
}

// A field's text with no length of its own: GTK's own buffer holds at most
// 65,534 bytes (GTK_ENTRY_BUFFER_MAX_SIZE) and cuts the rest away, where a
// comment holds up to 65,535 and a longer one is refused in the core's words
// (Qt's box sets no limit either). GTK's own password buffer derives the same
// way.
struct ZpfLongBuffer {
  GtkEntryBuffer parent;
  std::string *text;
};
struct ZpfLongBufferClass {
  GtkEntryBufferClass parent;
};
G_DEFINE_TYPE(ZpfLongBuffer, zpf_long_buffer, GTK_TYPE_ENTRY_BUFFER)
std::string &longText(GtkEntryBuffer *buffer) {
  return *reinterpret_cast<ZpfLongBuffer *>(buffer)->text;
}
size_t longOffset(const std::string &text, guint position) {
  return size_t(g_utf8_offset_to_pointer(text.c_str(), glong(position)) - text.c_str());
}
void zpf_long_buffer_init(ZpfLongBuffer *buffer) {
  zpfBarrier([&] { buffer->text = new std::string; });
}
void zpf_long_buffer_class_init(ZpfLongBufferClass *type) {
  zpfBarrier([&] {
    G_OBJECT_CLASS(type)->finalize = [](GObject *object) {
      zpfBarrier([&] {
        delete reinterpret_cast<ZpfLongBuffer *>(object)->text;
        G_OBJECT_CLASS(zpf_long_buffer_parent_class)->finalize(object);
      });
    };
    auto *buffer = GTK_ENTRY_BUFFER_CLASS(type);
    buffer->get_text = [](GtkEntryBuffer *self, gsize *bytes) -> const char * {
      return zpfBarrier([&] {
        if (bytes)
          *bytes = longText(self).size();
        return longText(self).c_str();
      });
    };
    buffer->get_length = [](GtkEntryBuffer *self) -> guint {
      return zpfBarrier(
          [&] { return guint(g_utf8_strlen(longText(self).c_str(), gssize(longText(self).size()))); });
    };
    buffer->insert_text = [](GtkEntryBuffer *self, guint position, const char *chars, guint count) -> guint {
      return zpfBarrier([&] {
        std::string &text = longText(self);
        text.insert(longOffset(text, position), chars,
                    size_t(g_utf8_offset_to_pointer(chars, glong(count)) - chars));
        gtk_entry_buffer_emit_inserted_text(self, position, chars, count);
        return count;
      });
    };
    // As GTK's own buffers: deleted-text's handler removes the text, so that
    // the handlers before it see what goes (GTK's default handler would
    // remove it from GTK's own storage, which this buffer leaves empty).
    buffer->delete_text = [](GtkEntryBuffer *self, guint position, guint count) -> guint {
      return zpfBarrier([&] {
        const std::string &text = longText(self);
        const guint length = guint(g_utf8_strlen(text.c_str(), gssize(text.size())));
        position = std::min(position, length);
        count = std::min(count, length - position);
        if (count > 0)
          gtk_entry_buffer_emit_deleted_text(self, position, count);
        return count;
      });
    };
    buffer->deleted_text = [](GtkEntryBuffer *self, guint position, guint count) {
      zpfBarrier([&] {
        std::string &text = longText(self);
        const size_t from = longOffset(text, position);
        text.erase(from, longOffset(text, position + count) - from);
        g_object_notify(G_OBJECT(self), "text");
        g_object_notify(G_OBJECT(self), "length");
      });
    };
  });
}

// One-line box (upstream's ComboDialog): the caption over the field holding
// text, OK (Enter in the field) and Cancel; Escape and the close button
// are Cancel. accept, when given, says why OK is refused, in the error line,
// the box staying open; with it, the field takes text of any length.
class LineDialog {
public:
  LineDialog(const char *name, const std::string &title, const std::string &caption, const std::string &text,
             std::function<std::string(const std::string &)> accept = {})
      : accept_(std::move(accept)) {
    window_ = GTK_WIDGET(g_object_ref_sink(gtk_window_new()));
    gtk_widget_set_name(window_, name);
    zpfSetWindowTitle(GTK_WINDOW(window_), title);
    GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *label = gtk_label_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(caption).c_str());
    gtk_widget_set_name(label, "caption");
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    if (accept_) {
      GtkEntryBuffer *any = GTK_ENTRY_BUFFER(g_object_new(zpf_long_buffer_get_type(), nullptr));
      field_ = gtk_entry_new_with_buffer(any);
      g_object_unref(any);
    } else {
      field_ = gtk_entry_new();
    }
    gtk_widget_set_name(field_, "name");
    gtk_editable_set_text(GTK_EDITABLE(field_), text.c_str());
    gtk_editable_set_width_chars(GTK_EDITABLE(field_), 60);
    gtk_entry_set_activates_default(GTK_ENTRY(field_), TRUE);
    gtk_label_set_mnemonic_widget(GTK_LABEL(label), field_);
    gtk_box_append(GTK_BOX(content), label);
    gtk_box_append(GTK_BOX(content), field_);
    error_ = gtk_label_new(nullptr);
    gtk_widget_set_name(error_, "error");
    gtk_label_set_xalign(GTK_LABEL(error_), 0);
    gtk_label_set_wrap(GTK_LABEL(error_), TRUE);
    gtk_widget_set_visible(error_, FALSE);
    gtk_box_append(GTK_BOX(content), error_);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    gtk_widget_set_margin_top(buttons, 6);
    GtkWidget *ok = gtk_button_new_with_label(zpfTr("OK").c_str());
    gtk_widget_set_name(ok, "ok");
    GtkWidget *cancel = gtk_button_new_with_label(zpfTr("Cancel").c_str());
    gtk_widget_set_name(cancel, "cancel");
    gtk_box_append(GTK_BOX(buttons), ok);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(content), buttons);
    gtk_window_set_child(GTK_WINDOW(window_), content);
    gtk_window_set_default_widget(GTK_WINDOW(window_), ok);
    zpfEscapeCloses(GTK_WINDOW(window_));
    g_signal_connect(ok, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                       zpfBarrier([&] { static_cast<LineDialog *>(self)->ok(); });
                     }),
                     this);
    modal_.answers(cancel, 0);
    gtk_widget_grab_focus(field_);
  }
  ~LineDialog() {
    gtk_window_destroy(GTK_WINDOW(window_));
    g_object_unref(window_);
  }
  LineDialog(const LineDialog &) = delete;
  LineDialog &operator=(const LineDialog &) = delete;
  // Shows the box until it closes: whether OK closed it, with the field's
  // text, which may hold a NUL.
  bool run(GtkWindow *parent, std::string &typed) {
    if (modal_.run(GTK_WINDOW(window_), parent) != 1)
      return false;
    fieldText(field_, typed);
    return true;
  }

private:
  void ok() {
    std::string typed;
    fieldText(field_, typed);
    const std::string refused = accept_ ? accept_(typed) : std::string();
    if (refused.empty())
      return modal_.finishWith(1);
    gtk_label_set_text(GTK_LABEL(error_), refused.c_str());
    gtk_widget_set_visible(error_, TRUE);
  }
  GtkWidget *window_ = nullptr, *field_ = nullptr, *error_ = nullptr;
  std::function<std::string(const std::string &)> accept_;
  ZpfGtkModal modal_{0};
};

// ------------------------------------------------------------------ Delete

// The core's freedesktop Trash, one item at a time, as Qt's zpfRunTrash: an
// item that cannot be moved is asked about over the window (Try Again, Skip
// or Cancel, and whether a Skip holds for the rest), one left where it was
// is listed with its reason, out of memory ends the run, reported, and
// nothing is ever deleted permanently instead (zpfm_trash.h). A Flat View
// item's folders are walked never through a link (zpf_trash_move).
int64_t runTrash(GtkWindow *parent, const std::string &title, const std::string &root,
                 const std::vector<std::string> &names) {
  ZpfWorkerState state;
  ZpfGtkProgress window(ZPF_OPERATION_DELETE, parent);
  state.gui = &window;
  const auto ask = [&](const std::string &name, const std::string &failure, bool *all) {
    const int said =
        zpfAsk(window.window(), title, zpfFrontendText(ZPF_FRONTEND_TEXT_TRASH_FAILED, name.c_str()),
               {zpfFrontendText(ZPF_FRONTEND_TEXT_TRY_AGAIN), zpfTr("Skip"), zpfTr("Cancel")}, 0, 2,
               zpfFrontendText(ZPF_FRONTEND_TEXT_FOR_ALL_ITEMS), all, "trashQuestion", failure);
    return said == 0 ? ZPF_TRASH_TRY_AGAIN : said == 1 ? ZPF_TRASH_SKIP : ZPF_TRASH_CANCEL;
  };
  return zpfRunWorker(
      window, state,
      [&]() -> int64_t {
        ZpfTrashRun run{sizeof(run), 0, 0, 0, 0, 0, 0, ZPFM_OK};
        zpf_trash_begin(&run, int64_t(names.size()));
        while (!zpf_trash_done(&run)) {
          {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.files = run.moved;
            state.filesTotal = int64_t(names.size());
          }
          if (state.check())
            return ZPFM_ERR_ABORTED;
          const std::string &name = names[size_t(run.item)];
          std::string scratch, message(65536, '\0');
          int64_t moved = zpfGtkSeams().trashing ? zpfGtkSeams().trashing(name.c_str()) : ZPFM_OK;
          if (moved == ZPFM_OK)
            moved = zpf_trash_move(root.c_str(), name.c_str(), zpfTextLookup, &scratch, &message[0],
                                   int64_t(message.size()));
          message.resize(std::strlen(message.c_str()));
          const int64_t next = zpf_trash_result(&run, moved);
          if (next < 0)
            return state.result = next;
          const std::string failure = moved == ZPFM_OK   ? std::string()
                                      : !message.empty() ? message
                                                         : zpfEngineError(moved);
          if (next == ZPF_TRASH_ASK) {
            bool all = false;
            int64_t answer = ZPF_TRASH_CANCEL;
            zpfOnMain([&] { answer = ask(name, failure, &all); });
            if (answer == ZPF_TRASH_SKIP) {
              std::lock_guard<std::mutex> lock(state.mutex);
              state.diagnostics.push_back(name + "\n" + failure);
            }
            zpf_trash_answer(&run, answer, all);
          } else if (moved != ZPFM_OK) {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.diagnostics.push_back(name + "\n" + failure);
          }
        }
        // A Cancel in the question says nothing more, as a cancel.
        return state.result = run.cancelled ? ZPFM_ERR_ABORTED : ZPFM_OK;
      },
      [&](int64_t active) {
        // The status is the window's title, as the desktop's file operation
        // says.
        window.update(state.snapshot(active), window.title(), root);
        state.drain(window);
      },
      [&](int64_t) { state.report(window); });
}

// A permanent delete on disk, as upstream's CFSFolder::Delete: one item at a
// time, Pause and Cancel between items, the first failure listed with its
// item and the run stopped (zpf_delete_items). Upstream's delete names
// neither a status nor an item (FSFolder.cpp).
int64_t runDelete(GtkWindow *parent, const std::string &root, const std::vector<const char *> &names) {
  ZpfWorkerState state;
  const ZpfmUpdateCallbacks events{sizeof(events),
                                   {sizeof(ZpfmReadCallbacks), &state, ZpfWorkerState::progress, nullptr},
                                   ZpfWorkerState::operationEvent};
  ZpfGtkProgress window(ZPF_OPERATION_DELETE, parent);
  state.gui = &window;
  return zpfRunWorker(
      window, state,
      [&] {
        return state.result = zpf_delete_items(root.c_str(), names.data(), int64_t(names.size()), &events);
      },
      [&](int64_t active) { window.update(state.snapshot(active), {}, {}); },
      [&](int64_t) { state.report(window); });
}
} // namespace

void zpfDelete(ZpfGtkPanel *panel, bool permanent, GtkWindow *parent) {
  const std::string source = panel->path();
  ZpfmFolder *const shown = panel->folder();
  const auto retained = panel->identity();
  const ZpfPlanInput input{0, shown, nullptr, 0, source.c_str(), nullptr, ZPFM_OK, nullptr, 0};
  zpfFollowPlan(
      parent, zpfTr("Delete"), permanent ? "ZPF_PERMANENT_DELETE" : "IDM_DELETE", input,
      [&](const ZpfPlanStep &step, std::string &, bool &) -> int64_t {
        // Tree view's question; nothing is removed on Enter alone.
        if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_DELETE_PLAN_HIDDEN)) {
          const int said =
              zpfAsk(parent, step.title, step.text, {zpfTr("&Yes"), zpfTr("&No"), zpfTr("&Cancel")}, 2, 2, {},
                     nullptr, "hiddenItems");
          return said == 0 ? ZPF_PLAN_YES : said == 1 ? ZPF_PLAN_NO : ZPF_PLAN_CANCEL;
        }
        // 7zFM's Yes, No and Cancel; only Yes deletes, the default for the
        // Trash alone. The folder and the names are below the question.
        if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_DELETE_PLAN_CONFIRM)) {
          const int said =
              zpfAsk(parent, step.title, step.text, {zpfTr("&Yes"), zpfTr("&No"), zpfTr("&Cancel")},
                     step.flags & ZPF_DELETE_PLAN_YES ? 0 : 1, 2, {}, nullptr, "question", step.path);
          return said == 0 ? ZPF_PLAN_YES : said == 1 ? ZPF_PLAN_NO : ZPF_PLAN_CANCEL;
        }
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfBox(parent, step.title, step.text);
          return ZPF_PLAN_OK;
        }
        std::vector<const char *> items(step.items, step.items + step.count);
        if (step.what == ZPF_DELETE_PLAN_ARCHIVE) {
          ZpfWorkerState state;
          ZpfGtkProgress window(ZPF_OPERATION_DELETE, parent);
          return zpfRunOperation(window, state, [&](const ZpfmUpdateCallbacks *events) {
            return zpf_operation_mutation_delete(retained.get(), items.data(), int64_t(items.size()), events);
          });
        }
        // Below the panel's folder, never through a link (Flat View).
        if (step.what == ZPF_DELETE_PLAN_DELETE)
          return runDelete(parent, step.path, items);
        return runTrash(parent, step.title, step.path, std::vector<std::string>(items.begin(), items.end()));
      },
      [&](const ZpfPlanStep &) {
        relisted(parent, panel, shown, retained, zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED));
      });
}

// -------------------------------------------------- Rename and the Creates

// Rename's plan held at its dialog's step while the name is edited in the
// list, with what the panel showed and the name typed.
struct ZpfNamePlan {
  std::string source, typed;
  ZpfmFolder *shown = nullptr;
  ZpfGtkPanel::Identity retained;
  ZpfCommandPlan *plan = nullptr;
  ZpfPlanStep step{};
  ~ZpfNamePlan() { zpf_command_plan_free(plan); }
};

// As upstream's RenameFile. A refusal is said, but not of a click, as
// upstream's OnBeginLabelEdit.
void zpfEditName(ZpfGtkPanel *panel, GtkWindow *parent, bool clicked) {
  const auto begun = std::make_shared<ZpfNamePlan>();
  begun->source = panel->path();
  begun->shown = panel->folder();
  begun->retained = panel->identity();
  const ZpfPlanInput input{0, begun->shown, nullptr, 0, begun->source.c_str(), nullptr, ZPFM_OK, nullptr, 0};
  std::string scratch;
  if (zpf_command_plan("IDM_RENAME", &input, zpfTextLookup, &scratch, &begun->plan, &begun->step) != ZPFM_OK ||
      begun->step.kind != ZPF_PLAN_DIALOG) {
    if (!clicked)
      zpfMutateName(panel, "IDM_RENAME", parent);
    return;
  }
  panel->editName(begun->step.name, [panel, parent, begun](const std::string &name) {
    begun->typed = name;
    zpfMutateName(panel, "IDM_RENAME", parent, begun.get());
  });
}

void zpfMutateName(ZpfGtkPanel *panel, const char *symbol, GtkWindow *parent, ZpfNamePlan *begun) {
  const std::string source = begun ? begun->source : panel->path();
  ZpfmFolder *const shown = begun ? begun->shown : panel->folder();
  const auto retained = begun ? begun->retained : panel->identity();
  const int64_t op = !std::strcmp(symbol, "IDM_RENAME")          ? ZPFM_MUTATE_RENAME
                     : !std::strcmp(symbol, "IDM_CREATE_FOLDER") ? ZPFM_MUTATE_CREATE_FOLDER
                                                                 : ZPFM_MUTATE_CREATE_FILE;
  const ZpfPlanInput input{0, shown, nullptr, 0, source.c_str(), nullptr, ZPFM_OK, nullptr, 0};
  zpfFollowPlan(
      parent, "7zpfm",
      [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) -> int64_t {
        if (!begun)
          return zpf_command_plan(symbol, &input, zpfTextLookup, user, plan, step);
        *plan = std::exchange(begun->plan, nullptr);
        *step = begun->step;
        return ZPFM_OK;
      },
      [&](const ZpfPlanStep &step, std::string &given, bool &gave) -> int64_t {
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfBox(parent, step.title, step.text);
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_DIALOG) {
          if (begun)
            given = begun->typed;
          else if (LineDialog box("nameDialog", step.title, step.text, step.name); !box.run(parent, given))
            return ZPF_PLAN_CANCEL;
          // A name the core cannot take closes the box and says why once.
          if (given.find('\0') != std::string::npos) {
            failedChange(parent, op, "", ZPFM_ERR_TEXT_NUL, 0);
            return ZPF_PLAN_CANCEL;
          }
          gave = true;
          return ZPF_PLAN_OK;
        }
        // In an archive on its view, its window listing a failure; a cancel
        // says nothing.
        if (step.what == ZPF_NAME_PLAN_ARCHIVE) {
          if (step.flags == ZPFM_MUTATE_CREATE_FOLDER) {
            ZpfGtkProgress window(zpfTr("Create Folder"), parent);
            return runChange(window, step.name, [&](const ZpfmUpdateCallbacks *events) {
              return zpf_operation_mutation_create_folder(retained.get(), step.name, events);
            });
          }
          ZpfGtkProgress window(ZPF_OPERATION_RENAME, parent);
          return runChange(window, step.name, [&](const ZpfmUpdateCallbacks *events) {
            return zpf_operation_mutation_rename(retained.get(), step.name, step.text, events);
          });
        }
        // Below the panel's folder, never through a link: a Flat View item in
        // a subfolder, a nested new folder, a rename into a folder beside the
        // item. A failure closes the box and says why once.
        int64_t error = 0;
        const int64_t result =
            zpf_mutate_path(step.path, step.flags, step.name, *step.text ? step.text : nullptr, &error);
        if (result != ZPFM_OK)
          failedChange(parent, step.flags, step.name, result, error);
        return result;
      },
      [&](const ZpfPlanStep &step) {
        relisted(parent, panel, shown, retained, zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED), step.name,
                 (step.flags & ZPF_PLAN_LIST_ALONE) != 0);
      });
}

// ----------------------------------------------------------------- Comment

void zpfComment(ZpfGtkPanel *panel, GtkWindow *parent) {
  const std::string source = panel->path();
  ZpfmFolder *const shown = panel->folder();
  const auto retained = panel->identity();
  const ZpfPlanInput input{0, shown, nullptr, 0, source.c_str(), nullptr, ZPFM_OK, nullptr, 0};
  zpfFollowPlan(
      parent, "7zpfm", "IDM_COMMENT", input,
      [&](const ZpfPlanStep &step, std::string &given, bool &gave) -> int64_t {
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfBox(parent, step.title, step.text);
          return ZPF_PLAN_OK;
        }
        // The member's comment read on a worker, as Swift does: a password is
        // asked for when the archive needs one, and the window can be
        // cancelled; a failure is listed there.
        if (step.kind == ZPF_PLAN_RUN && step.what == ZPF_COMMENT_PLAN_READ) {
          ZpfGtkProgress window(ZPF_OPERATION_COMMENT, parent);
          std::string value;
          const int64_t read = runChange(window, step.name, [&](const ZpfmUpdateCallbacks *events) {
            // The length convention (zpfLengthString), read again when the
            // comment changed in between.
            int64_t r = ZPFM_OK;
            value = zpfLengthString(
                [&](char *out, int64_t capacity) {
                  return zpf_operation_comment_get(retained.get(), step.name, out, capacity, &events->read);
                },
                &r);
            return r;
          });
          given = value;
          gave = read == ZPFM_OK;
          return read;
        }
        if (step.kind == ZPF_PLAN_DIALOG) {
          // Upstream's ComboDialog: one line. An archive's item takes only a
          // comment the core accepts: another is refused in the box's error
          // line, in the core's words, and the box stays open.
          const bool checked = (step.flags & ZPF_COMMENT_PLAN_CHECKED) != 0;
          LineDialog box(
              "commentDialog", step.title, step.text, step.name, [checked](const std::string &typed) {
                return checked && zpf_operation_comment_check(typed.data(), int64_t(typed.size())) != ZPFM_OK
                           ? zpfCoreText(zpf_operation_comment_refusal_text)
                           : std::string();
              });
          if (!box.run(parent, given))
            return ZPF_PLAN_CANCEL;
          // A comment the core cannot take is said, and nothing is set.
          if (given.find('\0') != std::string::npos) {
            failedChange(parent, ZPF_MUTATE_COMMENT, "", ZPFM_ERR_TEXT_NUL, 0);
            return ZPF_PLAN_CANCEL;
          }
          gave = true;
          return ZPF_PLAN_OK;
        }
        if (step.what == ZPF_COMMENT_PLAN_ARCHIVE) {
          ZpfGtkProgress window(ZPF_OPERATION_COMMENT, parent);
          return runChange(window, step.name, [&](const ZpfmUpdateCallbacks *events) {
            return zpf_operation_mutation_comment(retained.get(), step.name, step.text, events);
          });
        }
        int64_t error = 0;
        const int64_t set = zpf_mutate_comment_set(step.path, step.name, step.text, &error);
        if (set != ZPFM_OK)
          failedChange(parent, ZPF_MUTATE_COMMENT, step.name, set, error);
        return set;
      },
      [&](const ZpfPlanStep &) {
        relisted(parent, panel, shown, retained, zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED));
      });
}

// -------------------------------------------------------------------- Link

namespace {
// Upstream's Link dialog (LinkDialog.rc), open across its plan's steps: Link
// ends a wait with the dialog still open; Cancel, Escape and the close
// button close it.
class LinkDialog {
public:
  LinkDialog(const ZpfPlanStep &step) {
    const std::string selected = step.name, destination = step.text;
    // What 7zFM's Link proposes for the item (zpf_link_proposal): a link is
    // opened to change it, anything else to make a new link to it.
    const auto proposed = [&](int64_t field) {
      return zpfCoreText(zpf_link_proposal, selected.c_str(),
                         destination.empty() ? nullptr : destination.c_str(), field);
    };
    window_ = GTK_WIDGET(g_object_ref_sink(gtk_window_new()));
    gtk_widget_set_name(window_, "linkDialog");
    zpfSetWindowTitle(GTK_WINDOW(window_), step.title);
    gtk_window_set_default_size(GTK_WINDOW(window_), 560, -1);
    GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
    const auto field = [&](const char *label, const char *id, const char *browseId,
                           const std::string &initial) {
      GtkWidget *heading = gtk_label_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr(label)).c_str());
      gtk_label_set_xalign(GTK_LABEL(heading), 0);
      gtk_box_append(GTK_BOX(content), heading);
      GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
      // A text, no list, as upstream's.
      GtkWidget *entry = gtk_entry_new();
      gtk_widget_set_name(entry, id);
      gtk_widget_set_hexpand(entry, TRUE);
      gtk_widget_set_direction(entry, GTK_TEXT_DIR_LTR);
      gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
      gtk_editable_set_text(GTK_EDITABLE(entry), initial.c_str());
      gtk_label_set_mnemonic_widget(GTK_LABEL(heading), entry);
      GtkWidget *browse = gtk_button_new_with_label(zpfTr("...").c_str());
      gtk_widget_set_name(browse, browseId);
      gtk_accessible_update_property(GTK_ACCESSIBLE(browse), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                     gtk_label_get_text(GTK_LABEL(heading)), -1);
      g_object_set_data(G_OBJECT(browse), "zpf-field", entry);
      g_signal_connect(browse, "clicked", G_CALLBACK(+[](GtkButton *pressed, gpointer self) {
                         zpfBarrier([&] {
                           auto &dialog = *static_cast<LinkDialog *>(self);
                           zpfChooseFolder(GTK_WINDOW(dialog.window_),
                                           GTK_WIDGET(g_object_get_data(G_OBJECT(pressed), "zpf-field")),
                                           &dialog.browsing_);
                         });
                       }),
                       this);
      gtk_box_append(GTK_BOX(row), entry);
      gtk_box_append(GTK_BOX(row), browse);
      gtk_box_append(GTK_BOX(content), row);
      return entry;
    };
    from_ = field(ZPF_TEXT("Link from:"), "from", "fromBrowse", proposed(ZPF_LINK_FROM));
    to_ = field(ZPF_TEXT("Link to:"), "to", "toBrowse", proposed(ZPF_LINK_TO));
    // A selected link's target as it stands (IDT_LINK_PATH_TO_CUR); names on
    // disk are never markup.
    GtkWidget *current = gtk_label_new(proposed(ZPF_LINK_CURRENT).c_str());
    gtk_widget_set_name(current, "current");
    gtk_label_set_xalign(GTK_LABEL(current), 0);
    gtk_label_set_selectable(GTK_LABEL(current), TRUE);
    gtk_box_append(GTK_BOX(content), current);
    GtkWidget *group = gtk_frame_new(zpfTr("Link Type").c_str());
    GtkWidget *types = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_start(types, 6);
    gtk_widget_set_margin_end(types, 6);
    gtk_widget_set_margin_top(types, 6);
    gtk_widget_set_margin_bottom(types, 6);
    hard_ = gtk_check_button_new_with_label(zpfTr("Hard Link").c_str());
    gtk_widget_set_name(hard_, "hard");
    GtkWidget *symbolic = gtk_check_button_new_with_label(zpfTr("Symbolic Link").c_str());
    gtk_widget_set_name(symbolic, "symbolic");
    gtk_check_button_set_group(GTK_CHECK_BUTTON(symbolic), GTK_CHECK_BUTTON(hard_));
    // The type 7zFM proposes (zpf_link_default_kind), each as the system
    // makes them.
    const bool hard = zpf_link_default_kind(selected.c_str()) == ZPF_LINK_HARD;
    gtk_check_button_set_active(GTK_CHECK_BUTTON(hard ? hard_ : symbolic), TRUE);
    gtk_widget_set_sensitive(hard_, (zpf_link_caps() & ZPF_LINK_CAP_HARD) != 0);
    gtk_widget_set_sensitive(symbolic, (zpf_link_caps() & ZPF_LINK_CAP_SYMBOLIC) != 0);
    gtk_box_append(GTK_BOX(types), hard_);
    gtk_box_append(GTK_BOX(types), symbolic);
    gtk_frame_set_child(GTK_FRAME(group), types);
    gtk_box_append(GTK_BOX(content), group);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    gtk_widget_set_margin_top(buttons, 6);
    GtkWidget *link = gtk_button_new_with_label(zpfTr("Link").c_str());
    gtk_widget_set_name(link, "link");
    GtkWidget *cancel = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Cancel")).c_str());
    gtk_widget_set_name(cancel, "cancel");
    gtk_box_append(GTK_BOX(buttons), link);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(content), buttons);
    gtk_window_set_child(GTK_WINDOW(window_), content);
    gtk_window_set_default_widget(GTK_WINDOW(window_), link);
    zpfEscapeCloses(GTK_WINDOW(window_));
    linkButton_ = link;
    cancelButton_ = cancel;
  }
  ~LinkDialog() {
    if (browsing_) {
      g_cancellable_cancel(browsing_);
      g_object_unref(browsing_);
    }
    gtk_window_destroy(GTK_WINDOW(window_));
    g_object_unref(window_);
  }
  LinkDialog(const LinkDialog &) = delete;
  LinkDialog &operator=(const LinkDialog &) = delete;
  GtkWindow *window() const { return GTK_WINDOW(window_); }
  // Shows the dialog until Link is pressed (true), the dialog still open, or
  // it is closed.
  bool untilLink(GtkWindow *parent) {
    ZpfGtkModal modal(0);
    modal.keepShown = true;
    modal.answers(linkButton_, 1);
    modal.answers(cancelButton_, 0);
    const bool pressed = modal.run(GTK_WINDOW(window_), parent) == 1;
    // The buttons answer the next wait's modal.
    g_signal_handlers_disconnect_matched(linkButton_, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, &modal);
    g_signal_handlers_disconnect_matched(cancelButton_, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, &modal);
    if (!pressed)
      gtk_widget_set_visible(window_, FALSE);
    return pressed;
  }
  GtkWidget *from() const { return from_; }
  GtkWidget *to() const { return to_; }
  bool hard() const { return gtk_check_button_get_active(GTK_CHECK_BUTTON(hard_)); }

private:
  GtkWidget *window_ = nullptr, *from_ = nullptr, *to_ = nullptr, *hard_ = nullptr, *linkButton_ = nullptr,
            *cancelButton_ = nullptr;
  GCancellable *browsing_ = nullptr;
};
} // namespace

void zpfLink(ZpfGtkPanel *panel, ZpfGtkPanel *other, GtkWindow *parent) {
  const std::string source = panel->path();
  ZpfmFolder *const shown = panel->folder();
  const auto retained = panel->identity();
  // The dialog, made at the plan's first dialog step, for the item it names.
  std::unique_ptr<LinkDialog> dialog;
  // Link from as typed, which the core cannot take when it holds a NUL: the
  // run then says so.
  int64_t typing = ZPFM_OK;
  const ZpfPlanInput input{
      0, shown, other ? other->folder() : nullptr, 0, source.c_str(), nullptr, ZPFM_OK, nullptr, 0};
  zpfFollowPlan(
      parent, "7zpfm", "IDM_LINK", input,
      [&](const ZpfPlanStep &step, std::string &given, bool &gave) -> int64_t {
        // Said in a box over the dialog, which stays open.
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfBox(dialog ? dialog->window() : parent, step.title, step.text);
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_RUN) {
          // The fields as typed; the core takes the link's folder and name
          // from them.
          std::string target;
          int64_t result = typing;
          if (result == ZPFM_OK && !fieldText(dialog->to(), target))
            result = ZPFM_ERR_TEXT_NUL;
          if (result == ZPFM_OK)
            result = zpf_link_create_path(step.path, step.name, target.c_str(),
                                          dialog->hard() ? ZPF_LINK_HARD : ZPF_LINK_SYMBOLIC);
          return result;
        }
        if (!dialog)
          dialog.reset(new LinkDialog(step));
        if (!dialog->untilLink(parent))
          return ZPF_PLAN_CANCEL;
        typing = fieldText(dialog->from(), given) ? ZPFM_OK : ZPFM_ERR_TEXT_NUL;
        // A NUL shown as U+FFFD still names a link, which the run refuses.
        for (size_t at = given.find('\0'); at != std::string::npos; at = given.find('\0', at))
          given.replace(at, 1, "\xEF\xBF\xBD");
        gave = true;
        return ZPF_PLAN_OK;
      },
      [&](const ZpfPlanStep &) {
        if (dialog)
          gtk_widget_set_visible(GTK_WIDGET(dialog->window()), FALSE);
        relisted(parent, panel, shown, retained, zpfTr("Link created; refresh failed"));
      });
}
