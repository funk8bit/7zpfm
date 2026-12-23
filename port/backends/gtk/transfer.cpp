// Copy and Move, with the question before a move out of an archive, and the
// plans' loop, as Qt's transfer.cpp.
#include "operations.h"

#include "../../abi/display/zpfm_display.h"
#include "../../abi/places/zpfm_places.h"
#include "../../abi/transfer/zpfm_transfer_run.h"
#include "../../abi/transfer/zpfm_transfer_target.h"
#include "../../core/os/fatal_exit.hpp"
#include "localisation.h"
#include "menu_bar.h"
#include "message.h"
#include "os_names.h"
#include "panel.h"
#include "progress_window.h"
#include "replace_dialog.h"
#include "seams.h"

#include <cstring>
#include <iterator>
#include <memory>
#include <new>
#include <vector>

void zpfFollowPlan(GtkWindow *parent, const std::string &title, const char *symbol, const ZpfPlanInput &input,
                   const std::function<int64_t(const ZpfPlanStep &, std::string &given, bool &gave)> &perform,
                   const std::function<void(const ZpfPlanStep &)> &list) {
  zpfFollowPlan(
      parent, title,
      [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
        return zpf_command_plan(symbol, &input, zpfTextLookup, user, plan, step);
      },
      perform, list);
}
int64_t
zpfFollowPlan(GtkWindow *parent, const std::string &title,
              const std::function<int64_t(ZpfCommandPlan **, ZpfPlanStep *, void *user)> &make,
              const std::function<int64_t(const ZpfPlanStep &, std::string &given, bool &gave)> &perform,
              const std::function<void(const ZpfPlanStep &)> &list, bool say) {
  std::string scratch;
  ZpfCommandPlan *plan = nullptr;
  ZpfPlanStep step{};
  int64_t r = make(&plan, &step, &scratch);
  while (r == ZPFM_OK && step.kind != ZPF_PLAN_DONE) {
    int64_t result = ZPFM_OK;
    std::string given;
    bool gave = false;
    if (step.kind != ZPF_PLAN_LIST)
      result = perform(step, given, gave);
    else
      list(step);
    r = zpf_command_plan_next(plan, result, gave ? given.c_str() : nullptr, zpfTextLookup, &scratch, &step);
  }
  zpf_command_plan_free(plan);
  if (r != ZPFM_OK && say)
    zpfBox(parent, title, zpfEngineError(r));
  return r;
}

namespace {
// A file that meets an existing file during a copy or move into a folder,
// asked with upstream's replace dialog; its "to all" answers and Auto Rename
// hold for the rest of the operation.
int64_t collisionAnswer(void *replace, const ZpfTransferCollision *c) {
  return zpf_replace_answer(static_cast<ZpfGtkReplace *>(replace)->askFromWorker(
                                {c->existing, c->incoming, c->existing_size, c->incoming_size,
                                 c->existing_time, c->incoming_time, c->times_known != 0}),
                            0);
}

// A field's whole text, a NUL too, as its buffer holds it; whether it holds
// none.
bool fieldText(GtkWidget *entry, std::string &out) {
  GtkEntryBuffer *buffer = gtk_entry_get_buffer(GTK_ENTRY(entry));
  out.assign(gtk_entry_buffer_get_text(buffer), gtk_entry_buffer_get_bytes(buffer));
  return out.find('\0') == std::string::npos;
}

// The folder chosen put in the chooser's entry, with its '/'; one with no
// local path is said over dialog, the entry kept.
void putChosen(GtkWindow *dialog, GtkWidget *entry, GFile *chosen) {
  const char *title = gtk_window_get_title(dialog);
  std::string text;
  if (!zpfChosenPath(dialog, title ? title : "", chosen, &text))
    return;
  if (text.empty() || text.back() != '/')
    text += '/';
  gtk_editable_set_text(GTK_EDITABLE(entry), text.c_str());
}
void chosenFolder(GObject *chooser, GAsyncResult *result, gpointer cancellable) {
  zpfBarrier([&] {
    GError *error = nullptr;
    GFile *chosen = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(chooser), result, &error);
    // A dialog gone first cancelled the chooser: nothing is left to fill.
    auto *entry = g_cancellable_is_cancelled(G_CANCELLABLE(cancellable))
                      ? nullptr
                      : GTK_WIDGET(g_object_get_data(G_OBJECT(cancellable), "zpf-field"));
    if (entry && chosen) {
      putChosen(GTK_WINDOW(g_object_get_data(G_OBJECT(cancellable), "zpf-dialog")), entry, chosen);
    } else if (entry && error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
               !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED)) {
      // A chooser that could not show is said, in the toolkit's words.
      auto *dialog = GTK_WINDOW(g_object_get_data(G_OBJECT(cancellable), "zpf-dialog"));
      zpfBox(dialog, gtk_window_get_title(dialog), error->message);
    }
    if (chosen)
      g_object_unref(chosen);
    if (error)
      g_error_free(error);
    g_object_unref(chooser);
    g_object_unref(cancellable);
  });
}
} // namespace

void zpfChooseFolder(GtkWindow *dialog, GtkWidget *entry, GCancellable **browsing) {
  if (*browsing) {
    g_cancellable_cancel(*browsing);
    g_object_unref(*browsing);
  }
  *browsing = g_cancellable_new();
  g_object_set_data(G_OBJECT(*browsing), "zpf-field", entry);
  g_object_set_data(G_OBJECT(*browsing), "zpf-dialog", dialog);
  GtkFileDialog *chooser = gtk_file_dialog_new();
  gtk_file_dialog_set_title(chooser, zpfTr("Specify a location for output folder").c_str());
  gtk_file_dialog_set_modal(chooser, TRUE);
  std::string folder;
  if (fieldText(entry, folder) && !folder.empty() && folder[0] == '/') {
    GFile *start = g_file_new_for_path(zpfNative(folder.c_str()).c_str());
    gtk_file_dialog_set_initial_folder(chooser, start);
    g_object_unref(start);
  }
  GFile *probed = nullptr;
  if (zpfGtkSeams().choosing && zpfGtkSeams().choosing(chooser, &probed)) {
    if (probed) {
      putChosen(dialog, entry, probed);
      g_object_unref(probed);
    }
    g_object_unref(chooser);
    return;
  }
  gtk_file_dialog_select_folder(chooser, dialog, *browsing, chosenFolder, g_object_ref(*browsing));
}

namespace {
// Upstream's Copy dialog (CopyDialog.rc): its heading, the destination box
// with the destination the plan offers and the destinations used before,
// "..." and the items' information; OK and Cancel.
class TransferDialog {
public:
  TransferDialog(const std::string &title, bool move, const std::string &offered, const std::string &info,
                 const ZpfHistory *history) {
    window_ = GTK_WIDGET(g_object_ref_sink(gtk_window_new()));
    gtk_widget_set_name(window_, "transferDialog");
    zpfSetWindowTitle(GTK_WINDOW(window_), title);
    GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *heading = gtk_label_new_with_mnemonic(
        ZpfGtkMenuBar::mnemonic(zpfTr(move ? ZPF_TEXT("Move to:") : ZPF_TEXT("Copy to:"))).c_str());
    gtk_widget_set_name(heading, "heading");
    gtk_label_set_xalign(GTK_LABEL(heading), 0);
    gtk_box_append(GTK_BOX(content), heading);
    // The box, upstream's CBS_DROPDOWN combo (G-01): an entry and its list's
    // button, drawn as one control, nothing typed listed.
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *combo = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(combo, "linked");
    gtk_widget_set_hexpand(combo, TRUE);
    path_ = gtk_entry_new();
    gtk_widget_set_name(path_, "path");
    gtk_widget_set_hexpand(path_, TRUE);
    gtk_editable_set_width_chars(GTK_EDITABLE(path_), 48);
    // A path reads left to right whatever the language.
    gtk_widget_set_direction(path_, GTK_TEXT_DIR_LTR);
    gtk_entry_set_activates_default(GTK_ENTRY(path_), TRUE);
    gtk_editable_set_text(GTK_EDITABLE(path_), offered.c_str());
    gtk_label_set_mnemonic_widget(GTK_LABEL(heading), path_);
    GtkWidget *list = gtk_menu_button_new();
    gtk_widget_set_name(list, "pathList");
    gtk_widget_set_focusable(list, FALSE);
    GtkStringList *entries = gtk_string_list_new(nullptr);
    for (int64_t i = 0; i < zpf_history_count(history); ++i)
      gtk_string_list_append(entries, zpf_history_entry(history, i));
    gtk_widget_set_sensitive(list, g_list_model_get_n_items(G_LIST_MODEL(entries)) > 0);
    GtkSingleSelection *selection = gtk_single_selection_new(G_LIST_MODEL(entries));
    gtk_single_selection_set_autoselect(selection, FALSE);
    gtk_single_selection_set_can_unselect(selection, TRUE);
    GtkListItemFactory *cells = gtk_signal_list_item_factory_new();
    g_signal_connect(cells, "setup", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *item, gpointer) {
                       zpfBarrier([&] {
                         GtkWidget *label = gtk_label_new(nullptr);
                         gtk_label_set_xalign(GTK_LABEL(label), 0);
                         gtk_widget_set_direction(label, GTK_TEXT_DIR_LTR);
                         gtk_list_item_set_child(GTK_LIST_ITEM(item), label);
                       });
                     }),
                     nullptr);
    g_signal_connect(cells, "bind", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *item, gpointer) {
                       zpfBarrier([&] {
                         auto *entry = GTK_STRING_OBJECT(gtk_list_item_get_item(GTK_LIST_ITEM(item)));
                         gtk_label_set_text(GTK_LABEL(gtk_list_item_get_child(GTK_LIST_ITEM(item))),
                                            gtk_string_object_get_string(entry));
                       });
                     }),
                     nullptr);
    GtkWidget *rows = gtk_list_view_new(GTK_SELECTION_MODEL(selection), cells);
    gtk_widget_set_name(rows, "pathRows");
    gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(rows), TRUE);
    g_signal_connect(rows, "activate", G_CALLBACK(+[](GtkListView *view, guint position, gpointer self) {
                       zpfBarrier([&] {
                         auto &dialog = *static_cast<TransferDialog *>(self);
                         auto *entry = GTK_STRING_OBJECT(
                             g_list_model_get_item(G_LIST_MODEL(gtk_list_view_get_model(view)), position));
                         if (!entry)
                           return;
                         gtk_editable_set_text(GTK_EDITABLE(dialog.path_),
                                               gtk_string_object_get_string(entry));
                         g_object_unref(entry);
                         gtk_popover_popdown(gtk_menu_button_get_popover(GTK_MENU_BUTTON(dialog.list_)));
                       });
                     }),
                     this);
    list_ = list;
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 300);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), rows);
    GtkWidget *popover = gtk_popover_new();
    gtk_popover_set_child(GTK_POPOVER(popover), scroll);
    gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(list), popover);
    gtk_box_append(GTK_BOX(combo), path_);
    gtk_box_append(GTK_BOX(combo), list);
    gtk_box_append(GTK_BOX(row), combo);
    // As upstream's OnButtonSetPath: a folder chosen from the text, with its
    // '/'.
    GtkWidget *browse = gtk_button_new_with_label("...");
    gtk_widget_set_name(browse, "browse");
    g_signal_connect(browse, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                       zpfBarrier([&] {
                         auto &dialog = *static_cast<TransferDialog *>(self);
                         zpfChooseFolder(GTK_WINDOW(dialog.window_), dialog.path_, &dialog.browsing_);
                       });
                     }),
                     this);
    gtk_box_append(GTK_BOX(row), browse);
    gtk_box_append(GTK_BOX(content), row);
    // The items' information, in the core's words; names shown as they are,
    // a long one never widening the dialog (upstream's SS_LEFTNOWORDWRAP).
    GtkWidget *shown = gtk_label_new(info.c_str());
    gtk_widget_set_name(shown, "info");
    gtk_label_set_xalign(GTK_LABEL(shown), 0);
    gtk_label_set_yalign(GTK_LABEL(shown), 0);
    gtk_label_set_ellipsize(GTK_LABEL(shown), PANGO_ELLIPSIZE_END);
    gtk_widget_set_vexpand(shown, TRUE);
    gtk_box_append(GTK_BOX(content), shown);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    gtk_widget_set_margin_top(buttons, 6);
    GtkWidget *ok = gtk_button_new_with_label(zpfTr("OK").c_str());
    gtk_widget_set_name(ok, "ok");
    GtkWidget *cancel = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Cancel")).c_str());
    gtk_widget_set_name(cancel, "cancel");
    gtk_box_append(GTK_BOX(buttons), ok);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(content), buttons);
    gtk_window_set_child(GTK_WINDOW(window_), content);
    gtk_window_set_default_widget(GTK_WINDOW(window_), ok);
    zpfEscapeCloses(GTK_WINDOW(window_));
    modal_.answers(ok, 1);
    modal_.answers(cancel, 0);
    gtk_widget_grab_focus(path_);
  }
  ~TransferDialog() {
    if (browsing_) {
      g_cancellable_cancel(browsing_);
      g_object_unref(browsing_);
    }
    gtk_window_destroy(GTK_WINDOW(window_));
    g_object_unref(window_);
  }
  TransferDialog(const TransferDialog &) = delete;
  TransferDialog &operator=(const TransferDialog &) = delete;
  // Shows the dialog until it closes: whether OK closed it, with the box's
  // text, which may hold a NUL.
  bool run(GtkWindow *parent, std::string &typed) {
    if (modal_.run(GTK_WINDOW(window_), parent) != 1)
      return false;
    fieldText(path_, typed);
    return true;
  }

private:
  GtkWidget *window_ = nullptr, *path_ = nullptr, *list_ = nullptr;
  GCancellable *browsing_ = nullptr;
  ZpfGtkModal modal_{0};
};
} // namespace

// A copy or move once its dialog was read (zpf_transfer_run), on a worker in
// its progress window: a typed archive opened with its password asked
// again, each file that meets a file asked about, items an archive holds
// replaced unasked; what it left out listed in the core's words.
int64_t zpfRunTransfer(GtkWindow *parent, const ZpfGtkPanel::Identity &source, const std::string &folder,
                       const std::vector<const char *> &items, const ZpfGtkPanel::Identity &destination,
                       const std::string &path, int64_t kind, bool move, int64_t flags,
                       std::vector<std::string> *listed) {
  ZpfWorkerState state;
  ZpfGtkProgress window(move ? ZPF_OPERATION_MOVE : ZPF_OPERATION_COPY, parent);
  ZpfGtkReplace replace(true, false, window.window());
  const ZpfTransferRun run{sizeof(run),
                           source.get(),
                           source || !folder.empty() ? folder.c_str() : nullptr,
                           items.data(),
                           int64_t(items.size()),
                           destination.get(),
                           path.c_str(),
                           destination ? ZPF_TARGET_OTHER_PANEL : kind,
                           (move ? ZPFM_TRANSFER_MOVE : 0) | flags};
  int64_t rows = 0;
  const int64_t result = zpfRunOperation(
      window, state,
      [&](const ZpfmUpdateCallbacks *events) {
        return zpf_transfer_run(&run, events, collisionAnswer, &replace);
      },
      listed ? &rows : nullptr);
  // A drag's rows, all or none, as Qt's: out of memory copying them ends the
  // copy as out of memory, said (its window has closed), none of them taken.
  if (listed)
    try {
      std::vector<std::string> taken;
      for (int64_t row = 0; row < rows; ++row)
        if (const char *line = zpf_progress_message(window.model(), row))
          taken.emplace_back(line);
      listed->insert(listed->end(), std::make_move_iterator(taken.begin()),
                     std::make_move_iterator(taken.end()));
    } catch (const std::bad_alloc &) {
      zpfBox(parent, window.title(), zpfEngineError(ZPFM_ERR_NO_MEM));
      return ZPFM_ERR_NO_MEM;
    }
  return result;
}

void zpfTransfer(const ZpfEngineLink *link, ZpfGtkPanel *panel, ZpfGtkPanel *other, const char *symbol,
                 GtkWindow *parent) {
  const bool move = !std::strcmp(symbol, "IDM_MOVE_TO") || !std::strcmp(symbol, "ZPF_MOVE_SAME");
  const std::string title = move ? zpfTr("Move") : zpfTr("Copy");
  // The folder as the panel shows it, and the folder and view it shows: the
  // questions' nested loops can navigate the panel.
  const std::string source = panel->path();
  ZpfmFolder *shown = panel->folder();
  auto identity = panel->identity();
  if (panel->inspection() && !identity) {
    zpfBox(parent, title, zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
    return;
  }
  // Captured before the dialog, which can outlive the panel's folder.
  const int64_t filesystem = panel->providerKind() == ZPFM_PROVIDER_FS ? 1 : 0;
  // How the dialog read the destination, kept for the run: the other
  // panel's view when it shows one.
  int64_t kind = 0;
  ZpfGtkPanel::Identity destination;
  const auto dialog = [&](const ZpfPlanStep &step, std::string &given) -> int64_t {
    // The destinations used before (FM/CopyHistory); none when the store is
    // not reachable. Memory that runs out takes the fatal exit.
    ZpfHistory *loaded = nullptr;
    const bool remembers = link && ZPF_HAS(link, settings_get) && ZPF_HAS(link, settings_set);
    if (remembers &&
        zpf_history_load(ZPF_CALL(link, settings_get), ZPF_HISTORY_COPY, &loaded) == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
    const std::unique_ptr<ZpfHistory, void (*)(ZpfHistory *)> history(loaded, zpf_history_free);
    std::string typed;
    {
      TransferDialog shownDialog(step.title, move, step.path, step.text, history.get());
      if (!shownDialog.run(parent, typed))
        return ZPF_PLAN_CANCEL;
    }
    // The typed destination, read as upstream reads it, before any progress.
    if (typed.find('\0') != std::string::npos) {
      zpfBox(parent, title, zpfTr("The text contains a NUL character."));
      return ZPF_PLAN_CANCEL;
    }
    const ZpfTransferTarget target{
        sizeof(target), typed.c_str(), source.c_str(), *step.name ? step.name : nullptr,
        step.items,     step.count,    filesystem};
    const std::string path = zpfSizedString(
        [&](char *out, int64_t capacity) { return zpf_transfer_target(&target, &kind, out, capacity); });
    // Missing folders are made first; a refusal, or a folder that could not
    // be made, is said in the core's words. A typed archive is opened when
    // the transfer runs (a 7zpfm extension).
    int64_t made = ZPFM_OK;
    if (kind == ZPF_TARGET_FOLDER || kind == ZPF_TARGET_NAME)
      made = zpf_transfer_target_make(kind, path.c_str());
    // The core's copies of the path out of memory: the dialog's, outside any
    // operation, at the fatal exit, as Swift's.
    if (made == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
    const std::string refused =
        zpfCoreText(zpf_transfer_refusal_text, kind, int64_t(move ? 1 : 0), path.c_str(), made);
    if (!refused.empty()) {
      zpfBox(parent, title, refused);
      return ZPF_PLAN_CANCEL;
    }
    // As OnCopy, the destination read goes first in the history, before
    // anything is copied; a history that cannot be saved stops nothing,
    // unless memory ran out: the fatal exit.
    if (history && zpf_history_save_copy(ZPF_CALL(link, settings_set), history.get(), &target, kind,
                                         path.c_str()) == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
    if (kind == ZPF_TARGET_OTHER_PANEL && other)
      destination = other->identity();
    given = path;
    return ZPF_PLAN_OK;
  };
  // As upstream's OnCopy, also after a failure or Cancel, each panel the
  // plan names listed again, unless it has since shown another folder: an
  // archive's view only once the archive has changed.
  const auto relist = [&](ZpfGtkPanel *listed, const ZpfGtkPanel::Identity &view) {
    std::string error;
    if (view && zpf_operation_identity_check(view.get()) != ZPFM_ERR_CHANGED)
      return;
    if (listed->folder() && !listed->refresh(&error) && !error.empty())
      zpfBox(parent, title, error);
  };
  const ZpfPlanInput input{
      0, shown, other ? other->folder() : nullptr, 0, source.c_str(), nullptr, ZPFM_OK, nullptr, 0};
  zpfFollowPlan(
      parent, title, symbol, input,
      [&](const ZpfPlanStep &step, std::string &given, bool &gave) -> int64_t {
        // Tree view: a move asks about selected items in collapsed folders;
        // nothing is moved on Enter alone.
        if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_TRANSFER_PLAN_HIDDEN)) {
          const int said =
              zpfAsk(parent, step.title, step.text, {zpfTr("&Yes"), zpfTr("&No"), zpfTr("&Cancel")}, 2, 2, {},
                     nullptr, "hiddenItems");
          return said == 0 ? ZPF_PLAN_YES : said == 1 ? ZPF_PLAN_NO : ZPF_PLAN_CANCEL;
        }
        // Moving out of an archive removes the items from it: Yes or No, No
        // the default, the items below.
        if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_TRANSFER_PLAN_MOVE_OUT))
          return zpfAsk(parent, step.title, step.text, {zpfTr("&Yes"), zpfTr("&No")}, 1, 1, {}, nullptr,
                        "question", step.path) == 0
                     ? ZPF_PLAN_YES
                     : ZPF_PLAN_NO;
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfBox(parent, step.title, step.text);
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_DIALOG) {
          const int64_t r = dialog(step, given);
          gave = r == ZPF_PLAN_OK;
          return r;
        }
        if (step.kind == ZPF_PLAN_MARKS) {
          if (!shown || panel->folder() != shown)
            return ZPFM_OK;
          const int64_t cleared = zpf_display_clear(shown, panel->options().alternative);
          panel->marksChanged(-1);
          return cleared;
        }
        // The run's window says how it ended.
        std::vector<const char *> items(step.items, step.items + step.count);
        return zpfRunTransfer(parent, identity, source, items, destination, step.path, kind,
                              (step.flags & ZPF_TRANSFER_PLAN_MOVE) != 0);
      },
      [&](const ZpfPlanStep &step) {
        if (step.panel && other) {
          relist(other, other->identity());
        } else if (!step.panel && panel->folder() == shown && panel->identity() == identity) {
          relist(panel, identity);
          // Its marks are this listing's from now on.
          shown = panel->folder();
          identity = panel->identity();
        }
      });
}
