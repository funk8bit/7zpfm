// The Extract dialog and Extract's command, as Qt's extract_dialog.cpp and
// the extract branch of its sevenzip_menu.cpp.
#include "extract_dialog.h"

#include "../../abi/archive/zpfm_operation_read.h"
#include "../../abi/commands/zpfm_command_plan.h"
#include "../../abi/extract/zpfm_extract_run.h"
#include "../../abi/replace/zpfm_replace.h"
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
#include <functional>
#include <new>
#include <stdexcept>
#include <vector>

namespace {
// A field's whole text, a NUL too, as its buffer holds it (GTK's own text
// ends at one); whether it holds none.
bool fieldText(GtkWidget *entry, std::string &out) {
  GtkEntryBuffer *buffer = gtk_entry_get_buffer(GTK_ENTRY(entry));
  out.assign(gtk_entry_buffer_get_text(buffer), gtk_entry_buffer_get_bytes(buffer));
  return out.find('\0') == std::string::npos;
}

// Each control writes the model as it changes: its field or option is the
// widget's "zpf-field" or "zpf-option"; a text holding a NUL stays out. The
// model out of memory keeps its old text, which the extraction would then
// read for the folder, the name or the password: the fatal exit.
void textChanged(GtkEditable *entry, gpointer model) {
  zpfBarrier([&] {
    std::string text;
    if (fieldText(GTK_WIDGET(entry), text) &&
        zpf_extract_set_text(static_cast<zpf_extract *>(model),
                             GPOINTER_TO_INT(g_object_get_data(G_OBJECT(entry), "zpf-field")),
                             text.c_str()) == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
  });
}
void optionToggled(GtkCheckButton *box, gpointer model) {
  zpfBarrier([&] {
    zpf_extract_set(static_cast<zpf_extract *>(model),
                    GPOINTER_TO_INT(g_object_get_data(G_OBJECT(box), "zpf-option")),
                    gtk_check_button_get_active(box) ? 1 : 0);
  });
}
void choiceChanged(GObject *down, GParamSpec *, gpointer model) {
  zpfBarrier([&] {
    const guint at = gtk_drop_down_get_selected(GTK_DROP_DOWN(down));
    if (at != GTK_INVALID_LIST_POSITION)
      zpf_extract_set(static_cast<zpf_extract *>(model),
                      GPOINTER_TO_INT(g_object_get_data(down, "zpf-option")), int64_t(at));
  });
}
// The visibility each check box sets: the separate folder's name, the
// password shown.
void nameShown(GtkCheckButton *box, gpointer name) {
  zpfBarrier([&] { gtk_widget_set_visible(GTK_WIDGET(name), gtk_check_button_get_active(box)); });
}
void passwordShown(GtkCheckButton *box, gpointer field) {
  zpfBarrier([&] { gtk_entry_set_visibility(GTK_ENTRY(field), gtk_check_button_get_active(box)); });
}
} // namespace

ZpfGtkExtract::ZpfGtkExtract(const std::string &title, const std::string &directory, const std::string &name,
                             const ZpfEngineLink *link, GtkWindow *parent)
    : parent_(parent), link_(link), title_(title) {
  // The model out of memory, outside any operation: the fatal exit (zpfFatal).
  if (const int opened = zpf_extract_open(1, directory.c_str(), name.c_str(), &model_)) {
    if (opened == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    throw std::runtime_error(zpfTr("Extract model unavailable"));
  }
  window_ = GTK_WIDGET(g_object_ref_sink(gtk_window_new()));
  gtk_widget_set_name(window_, "extractDialog");
  zpfSetWindowTitle(GTK_WINDOW(window_), title_);
  gtk_window_set_resizable(GTK_WINDOW(window_), FALSE);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 24);
  // The folder box, upstream's CBS_DROPDOWN combo (G-01): an entry and its
  // list's button, drawn as one control, nothing typed listed.
  GtkWidget *combo = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class(combo, "linked");
  gtk_widget_set_hexpand(combo, TRUE);
  directory_ = gtk_entry_new();
  gtk_widget_set_name(directory_, "directory");
  gtk_widget_set_hexpand(directory_, TRUE);
  gtk_editable_set_width_chars(GTK_EDITABLE(directory_), 40);
  // A path reads left to right whatever the language.
  gtk_widget_set_direction(directory_, GTK_TEXT_DIR_LTR);
  gtk_entry_set_activates_default(GTK_ENTRY(directory_), TRUE);
  gtk_editable_set_text(GTK_EDITABLE(directory_), directory.c_str());
  g_object_set_data(G_OBJECT(directory_), "zpf-field", GINT_TO_POINTER(ZPF_E_DIRECTORY));
  g_signal_connect(directory_, "changed", G_CALLBACK(textChanged), model_);
  list_ = gtk_menu_button_new();
  gtk_widget_set_name(list_, "directoryList");
  gtk_widget_set_focusable(list_, FALSE);
  folders_ = gtk_string_list_new(nullptr);
  GtkSingleSelection *selection = gtk_single_selection_new(G_LIST_MODEL(g_object_ref(folders_)));
  gtk_single_selection_set_autoselect(selection, FALSE);
  gtk_single_selection_set_can_unselect(selection, TRUE);
  GtkListItemFactory *rows = gtk_signal_list_item_factory_new();
  g_signal_connect(rows, "setup", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *item, gpointer) {
                     zpfBarrier([&] {
                       GtkWidget *label = gtk_label_new(nullptr);
                       gtk_label_set_xalign(GTK_LABEL(label), 0);
                       gtk_widget_set_direction(label, GTK_TEXT_DIR_LTR);
                       gtk_list_item_set_child(GTK_LIST_ITEM(item), label);
                     });
                   }),
                   nullptr);
  g_signal_connect(rows, "bind", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *item, gpointer) {
                     zpfBarrier([&] {
                       auto *folder = GTK_STRING_OBJECT(gtk_list_item_get_item(GTK_LIST_ITEM(item)));
                       gtk_label_set_text(GTK_LABEL(gtk_list_item_get_child(GTK_LIST_ITEM(item))),
                                          gtk_string_object_get_string(folder));
                     });
                   }),
                   nullptr);
  rows_ = gtk_list_view_new(GTK_SELECTION_MODEL(selection), rows);
  gtk_widget_set_name(rows_, "directoryRows");
  gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(rows_), TRUE);
  g_signal_connect(rows_, "activate", G_CALLBACK(picked), this);
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 300);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), rows_);
  GtkWidget *popover = gtk_popover_new();
  gtk_popover_set_child(GTK_POPOVER(popover), scroll);
  gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
  gtk_menu_button_set_popover(GTK_MENU_BUTTON(list_), popover);
  gtk_box_append(GTK_BOX(combo), directory_);
  gtk_box_append(GTK_BOX(combo), list_);
  GtkWidget *label = gtk_label_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("E&xtract to:")).c_str());
  gtk_widget_set_name(label, "directory_label");
  gtk_label_set_xalign(GTK_LABEL(label), 0);
  gtk_label_set_mnemonic_widget(GTK_LABEL(label), directory_);
  gtk_grid_attach(GTK_GRID(grid), label, 0, 0, 2, 1);
  gtk_grid_attach(GTK_GRID(grid), combo, 0, 1, 2, 1);
  // Upstream's "..." (MyBrowseForFolder).
  GtkWidget *browser = gtk_button_new_with_label("...");
  gtk_widget_set_name(browser, "browse");
  g_signal_connect(browser, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                     zpfBarrier([&] { static_cast<ZpfGtkExtract *>(self)->browse(); });
                   }),
                   this);
  gtk_grid_attach(GTK_GRID(grid), browser, 2, 1, 1, 1);
  int64_t value = 0;
  const auto check = [&](const char *id, const char *text, int option) {
    GtkWidget *box = *text ? gtk_check_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr(text)).c_str())
                           : gtk_check_button_new();
    gtk_widget_set_name(box, id);
    zpf_extract_get(model_, option, &value);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(box), value != 0);
    g_object_set_data(G_OBJECT(box), "zpf-option", GINT_TO_POINTER(option));
    g_signal_connect(box, "toggled", G_CALLBACK(optionToggled), model_);
    return box;
  };
  const auto edit = [&](const char *id, int field) {
    GtkWidget *entry = gtk_entry_new();
    gtk_widget_set_name(entry, id);
    gtk_editable_set_text(GTK_EDITABLE(entry), zpf_extract_text(model_, field));
    gtk_widget_set_direction(entry, GTK_TEXT_DIR_LTR);
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    g_object_set_data(G_OBJECT(entry), "zpf-field", GINT_TO_POINTER(field));
    g_signal_connect(entry, "changed", G_CALLBACK(textChanged), model_);
    return entry;
  };
  // The separate folder: its check box, unlabelled as upstream's, and its
  // name, shown while it is checked.
  GtkWidget *splitRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  split_ = check("split", "", ZPF_E_SPLIT);
  gtk_accessible_update_property(GTK_ACCESSIBLE(split_), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                 zpfTr("Separate destination folder name").c_str(), -1);
  name_ = edit("name", ZPF_E_NAME);
  gtk_widget_set_hexpand(name_, TRUE);
  g_signal_connect(split_, "toggled", G_CALLBACK(nameShown), name_);
  gtk_box_append(GTK_BOX(splitRow), split_);
  gtk_box_append(GTK_BOX(splitRow), name_);
  gtk_grid_attach(GTK_GRID(grid), splitRow, 0, 2, 1, 1);
  // The path and overwrite modes, each a drop-down of the core's choices.
  std::vector<GtkWidget *> downs;
  const auto choices = [&](const char *id, const char *text, int option, int row) {
    std::vector<std::string> words;
    for (int64_t i = 0; const char *s = zpf_extract_choice(option, i); ++i)
      words.push_back(zpfTr(s));
    std::vector<const char *> shown;
    for (const auto &word : words)
      shown.push_back(word.c_str());
    shown.push_back(nullptr);
    GtkWidget *down = gtk_drop_down_new_from_strings(shown.data());
    gtk_widget_set_name(down, id);
    zpf_extract_get(model_, option, &value);
    if (value >= 0 && size_t(value) < words.size())
      gtk_drop_down_set_selected(GTK_DROP_DOWN(down), guint(value));
    g_object_set_data(G_OBJECT(down), "zpf-option", GINT_TO_POINTER(option));
    g_signal_connect(down, "notify::selected", G_CALLBACK(choiceChanged), model_);
    GtkWidget *modeCaption = gtk_label_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr(text)).c_str());
    gtk_widget_set_name(modeCaption, (std::string(id) + "_label").c_str());
    gtk_label_set_xalign(GTK_LABEL(modeCaption), 0);
    gtk_label_set_mnemonic_widget(GTK_LABEL(modeCaption), down);
    gtk_grid_attach(GTK_GRID(grid), modeCaption, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), down, 0, row + 1, 1, 1);
    downs.push_back(down);
    return down;
  };
  choices("path_mode", ZPF_TEXT("Path mode:"), ZPF_E_PATH_MODE, 3);
  GtkWidget *eliminate = check("elim_dup", ZPF_TEXT("Eliminate duplication of root folder"), ZPF_E_ELIM_DUP);
  gtk_grid_attach(GTK_GRID(grid), eliminate, 0, 5, 1, 1);
  choices("overwrite_mode", ZPF_TEXT("Overwrite mode:"), ZPF_E_OVERWRITE_MODE, 6);
  // The password, hidden unless Show Password is checked.
  GtkWidget *group = gtk_frame_new(zpfTr("Password").c_str());
  gtk_widget_set_name(group, "password_group");
  gtk_widget_set_valign(group, GTK_ALIGN_START);
  GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_margin_start(inner, 6);
  gtk_widget_set_margin_end(inner, 6);
  gtk_widget_set_margin_top(inner, 6);
  gtk_widget_set_margin_bottom(inner, 6);
  password_ = edit("password", ZPF_E_PASSWORD);
  gtk_entry_set_input_purpose(GTK_ENTRY(password_), GTK_INPUT_PURPOSE_PASSWORD);
  GtkWidget *passwordShow = check("show_password", ZPF_TEXT("Show Password"), ZPF_E_SHOW_PASSWORD);
  g_signal_connect(passwordShow, "toggled", G_CALLBACK(passwordShown), password_);
  gtk_box_append(GTK_BOX(inner), password_);
  gtk_box_append(GTK_BOX(inner), passwordShow);
  gtk_frame_set_child(GTK_FRAME(group), inner);
  gtk_grid_attach(GTK_GRID(grid), group, 1, 2, 2, 4);
  // Restore file security as the core's caps allow it (never on Linux).
  zpf_extract_info info{};
  zpf_extract_info_get(model_, &info);
  GtkWidget *security = check("security", ZPF_TEXT("Restore file security"), ZPF_E_SECURITY);
  gtk_widget_set_sensitive(security, (info.caps & ZPF_E_CAP_SECURITY) != 0);
  gtk_widget_set_tooltip_text(
      security, zpfTr("Windows file security restoration is unavailable on this backend.").c_str());
  gtk_grid_attach(GTK_GRID(grid), security, 1, 6, 2, 1);
  gtk_box_append(GTK_BOX(content), grid);
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_halign(row, GTK_ALIGN_END);
  GtkWidget *ok = gtk_button_new_with_label(zpfTr("OK").c_str());
  gtk_widget_set_name(ok, "ok");
  g_signal_connect(ok, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                     zpfBarrier([&] { static_cast<ZpfGtkExtract *>(self)->accept(); });
                   }),
                   this);
  GtkWidget *cancel = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Cancel")).c_str());
  gtk_widget_set_name(cancel, "cancel");
  g_signal_connect(cancel, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                     zpfBarrier([&] {
                       if (auto *modal = static_cast<ZpfGtkExtract *>(self)->modal_)
                         modal->finishWith(0);
                     });
                   }),
                   this);
  // Help: Extract's page (zpf_help_text), over the dialog.
  GtkWidget *help = gtk_button_new_with_label(zpfTr("Help").c_str());
  gtk_widget_set_name(help, "help");
  g_signal_connect(
      help, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
        zpfBarrier([&] { zpfShowHelp(static_cast<ZpfGtkExtract *>(self)->window(), ZPF_HELP_EXTRACT); });
      }),
      this);
  gtk_box_append(GTK_BOX(row), ok);
  gtk_box_append(GTK_BOX(row), cancel);
  gtk_box_append(GTK_BOX(row), help);
  gtk_box_append(GTK_BOX(content), row);
  gtk_window_set_child(GTK_WINDOW(window_), content);
  gtk_window_set_default_widget(GTK_WINDOW(window_), ok);
  zpfEscapeCloses(GTK_WINDOW(window_));
  // The remembered choices, each read on its own as upstream reads its
  // registry values; running out of memory ends as upstream's does.
  if (link_ && ZPF_HAS(link_, settings_get)) {
    if (zpf_extract_load(model_, ZPF_CALL(link_, settings_get)) == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    for (GtkWidget *down : downs) {
      const guint count = g_list_model_get_n_items(gtk_drop_down_get_model(GTK_DROP_DOWN(down)));
      zpf_extract_get(model_, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(down), "zpf-option")), &value);
      if (value >= 0 && value < int64_t(count))
        gtk_drop_down_set_selected(GTK_DROP_DOWN(down), guint(value));
    }
    for (GtkWidget *box : {split_, eliminate, passwordShow}) {
      zpf_extract_get(model_, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(box), "zpf-option")), &value);
      gtk_check_button_set_active(GTK_CHECK_BUTTON(box), value != 0);
    }
    // The folder box as upstream's dialog opens: the folder, or with the
    // separate folder off the whole path, the archive's folder included.
    int64_t split = 0;
    zpf_extract_get(model_, ZPF_E_SPLIT, &split);
    const std::string folder = zpf_extract_text(model_, ZPF_E_DIRECTORY),
                      named = zpf_extract_text(model_, ZPF_E_NAME);
    const std::string opening = zpfSizedString([&](char *out, int64_t capacity) {
      return zpf_extract_open_text(folder.c_str(), named.c_str(), split, out, capacity);
    });
    if (!opening.empty())
      gtk_editable_set_text(GTK_EDITABLE(directory_), opening.c_str());
    // The folders extracted to before (Extraction/PathHistory), listed below
    // the proposed folder, which stays the text.
    if (ZPF_HAS(link_, settings_set)) {
      if (zpf_history_load(ZPF_CALL(link_, settings_get), ZPF_HISTORY_EXTRACT, &history_) == ZPFM_ERR_NO_MEM)
        throw std::bad_alloc();
      for (int64_t i = 0; i < zpf_history_count(history_); ++i)
        gtk_string_list_append(folders_, zpf_history_entry(history_, i));
    }
  }
  gtk_widget_set_visible(name_, gtk_check_button_get_active(GTK_CHECK_BUTTON(split_)));
  gtk_entry_set_visibility(GTK_ENTRY(password_), gtk_check_button_get_active(GTK_CHECK_BUTTON(passwordShow)));
  gtk_widget_grab_focus(directory_);
}

ZpfGtkExtract::~ZpfGtkExtract() {
  if (browsing_) {
    g_cancellable_cancel(browsing_);
    g_object_unref(browsing_);
  }
  gtk_window_destroy(GTK_WINDOW(window_));
  g_object_unref(window_);
  g_object_unref(folders_);
  zpf_history_free(history_);
  zpf_extract_close(model_);
}

bool ZpfGtkExtract::run() {
  ZpfGtkModal modal(0);
  modal_ = &modal;
  const int answer = modal.run(window(), parent_);
  modal_ = nullptr;
  return answer == 1;
}

void ZpfGtkExtract::accept() {
  // As every password field, it refuses a NUL rather than pass on what
  // precedes it (ZPF_ARCHIVE_PASSWORD_NUL); the folder and name as every
  // typed text (ZPFM_ERR_TEXT_NUL).
  std::string password, folder, name;
  if (!fieldText(password_, password)) {
    zpfBox(window(), title_, zpfFrontendText(ZPF_FRONTEND_TEXT_PASSWORD_NUL));
    return;
  }
  // The name only when it is used (a separate folder), as Qt's.
  const bool split = gtk_check_button_get_active(GTK_CHECK_BUTTON(split_));
  if (!fieldText(directory_, folder) || (split && !fieldText(name_, name))) {
    zpfBox(window(), title_, zpfTr("The text contains a NUL character."));
    return;
  }
  // A choice that cannot be saved does not stop the extraction, as upstream
  // ignores its CInfo::Save; one out of memory ends 7zpfm (zpfFatal), as the
  // history's does.
  if (link_ && ZPF_HAS(link_, settings_set) &&
      zpf_extract_save(model_, ZPF_CALL(link_, settings_set)) == ZPFM_ERR_NO_MEM)
    throw std::bad_alloc();
  // The folder typed or picked goes first in the history (the core decides
  // whether the entry picked last is still picked); out of memory ends.
  if (history_ && zpf_history_save_extract(ZPF_CALL(link_, settings_set), history_, folder.c_str(),
                                           split ? name.c_str() : nullptr, pick_) == ZPFM_ERR_NO_MEM)
    throw std::bad_alloc();
  if (modal_)
    modal_->finishWith(1);
}

void ZpfGtkExtract::picked(GtkListView *, guint position, gpointer self) {
  zpfBarrier([&] {
    auto &dialog = *static_cast<ZpfGtkExtract *>(self);
    if (position >= g_list_model_get_n_items(G_LIST_MODEL(dialog.folders_)))
      return;
    dialog.pick_ = int64_t(position);
    gtk_editable_set_text(GTK_EDITABLE(dialog.directory_),
                          gtk_string_list_get_string(dialog.folders_, position));
    gtk_menu_button_popdown(GTK_MENU_BUTTON(dialog.list_));
  });
}

// Upstream's "..." (MyBrowseForFolder): its instruction as the chooser's
// title, starting at the box's folder, given as the system's bytes; the
// folder chosen goes into the box as text (take). The probe build may answer
// the chooser (seams.h's choosing).
void ZpfGtkExtract::browse() {
  if (browsing_) {
    g_cancellable_cancel(browsing_);
    g_object_unref(browsing_);
  }
  browsing_ = g_cancellable_new();
  g_object_set_data(G_OBJECT(browsing_), "zpf-dialog", this);
  GtkFileDialog *chooser = gtk_file_dialog_new();
  gtk_file_dialog_set_title(chooser, zpfTr("Specify a location for extracted files.").c_str());
  gtk_file_dialog_set_modal(chooser, TRUE);
  std::string folder;
  if (fieldText(directory_, folder) && !folder.empty() && folder[0] == '/') {
    GFile *start = g_file_new_for_path(zpfNative(folder.c_str()).c_str());
    gtk_file_dialog_set_initial_folder(chooser, start);
    g_object_unref(start);
  }
  GFile *probed = nullptr;
  if (zpfGtkSeams().choosing && zpfGtkSeams().choosing(chooser, &probed)) {
    if (probed) {
      take(probed);
      g_object_unref(probed);
    }
    g_object_unref(chooser);
    return;
  }
  gtk_file_dialog_select_folder(chooser, window(), browsing_, browsed, g_object_ref(browsing_));
}

// The folder chosen in the box, the system's bytes taken as text; one with
// no local path is said, the box kept.
void ZpfGtkExtract::take(GFile *chosen) {
  std::string path;
  if (zpfChosenPath(window(), title_, chosen, &path))
    gtk_editable_set_text(GTK_EDITABLE(directory_), path.c_str());
}

void ZpfGtkExtract::browsed(GObject *chooser, GAsyncResult *result, gpointer cancellable) {
  zpfBarrier([&] {
    GError *error = nullptr;
    GFile *chosen = gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(chooser), result, &error);
    // A window gone first cancelled the chooser: nothing is left to fill.
    auto *dialog = g_cancellable_is_cancelled(G_CANCELLABLE(cancellable))
                       ? nullptr
                       : static_cast<ZpfGtkExtract *>(g_object_get_data(G_OBJECT(cancellable), "zpf-dialog"));
    if (dialog && chosen) {
      dialog->take(chosen);
    } else if (dialog && error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
               !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED)) {
      // A chooser that could not show is said, in the toolkit's words.
      zpfBox(dialog->window(), dialog->title_, error->message);
    }
    if (chosen)
      g_object_unref(chosen);
    if (error)
      g_error_free(error);
    g_object_unref(chooser);
    g_object_unref(cancellable);
  });
}

// ------------------------------------------------------------ the command

namespace {
// A file that meets an existing name while extracting, asked with upstream's
// replace dialog and both files' sizes and times. The dialog's model keeps
// the answers that hold for the rest of the operation (the "to all" answers
// and Auto Rename), so the engine's own policy stays unset.
int64_t extractCollision(void *user, const ZpfExtractCollision *c, int64_t *all) {
  *all = 0;
  const std::string existing = std::string(c->existing) + (c->existing_directory ? "/" : ""),
                    incoming = std::string(c->path) + (c->incoming_directory ? "/" : "");
  return zpf_replace_answer(static_cast<ZpfGtkReplace *>(user)->askFromWorker(
                                {existing.c_str(), incoming.c_str(), c->existing_size, c->incoming_size,
                                 c->existing_time, c->incoming_time, true}),
                            1);
}
// What absolute paths put outside the chosen folder, asked before anything is
// written; Cancel is the default.
int64_t extractOutside(void *user, const char *text) {
  int64_t answer = 0;
  zpfOnMain([&] {
    GtkWindow *parent = gtk_window_get_transient_for(static_cast<ZpfGtkReplace *>(user)->window());
    answer = zpfAsk(parent, zpfTr("Extract"), text, {zpfTr("Extract"), zpfTr("&Cancel")}, 1, 1, {}, nullptr,
                    "extractOutside") == 0
                 ? 1
                 : 0;
  });
  return answer;
}
} // namespace

void zpfExtract(const ZpfEngineLink *link, ZpfGtkPanel *panel, const char *symbol, GtkWindow *parent,
                const std::vector<std::string> *archives) {
  // The menu bar's and the toolbar's Extract act on every item when none is
  // selected (upstream's Get_ItemIndices_OperSmart).
  const bool toolbar = !std::strcmp(symbol, "kMenuCmdID_Toolbar_Extract");
  // Names that cannot be read start nothing, said.
  std::vector<std::string> names = archives ? *archives : std::vector<std::string>();
  if (const int64_t read =
          archives ? ZPFM_OK
                   : panel->selectedNames(toolbar ? ZPFM_SEL_OPERATED_SMART : ZPFM_SEL_OPERATED, &names);
      read != ZPFM_OK) {
    zpfBox(parent, zpfTr("Extract"), zpfEngineError(read));
    return;
  }
  if (names.empty())
    return;
  std::vector<const char *> items;
  for (const auto &name : names)
    items.push_back(name.c_str());
  // The folder as the panel shows it, and the folder and archive view it
  // shows: the questions' nested loops can navigate the panel, and a path
  // alone cannot tell leaving and returning to the same folder apart.
  const std::string folder = panel->path();
  ZpfmFolder *const shown = panel->folder();
  const auto retained = archives ? decltype(panel->identity())() : panel->identity();
  const std::string title = zpfTr("Extract");
  std::string password;
  bool dialogued = false;
  ZpfGtkReplace replace(true, false, parent);
  ZpfExtractOptions options{ZPF_EXTRACT_OPTIONS_VERSION,
                            sizeof(options),
                            0,
                            0,
                            0,
                            nullptr,
                            &replace,
                            extractCollision,
                            extractOutside};
  // One operation on a worker in Extract's window.
  const auto run = [&](const std::function<int64_t(const ZpfmUpdateCallbacks *)> &operation) {
    ZpfWorkerState state;
    ZpfGtkProgress window(ZPF_OPERATION_EXTRACT, parent);
    return zpfRunOperation(window, state, operation);
  };
  // The dialog's step and the run's.
  const auto perform = [&](const ZpfPlanStep &step, std::string &given) -> int64_t {
    if (step.kind == ZPF_PLAN_DIALOG) {
      ZpfGtkExtract dialog(step.title, step.path, step.name, link, parent);
      if (!dialog.run())
        return ZPF_PLAN_CANCEL;
      dialogued = true;
      const zpf_extract *chosen = dialog.state();
      zpf_extract_get(chosen, ZPF_E_PATH_MODE, &options.path_mode);
      zpf_extract_get(chosen, ZPF_E_OVERWRITE_MODE, &options.overwrite_mode);
      zpf_extract_get(chosen, ZPF_E_ELIM_DUP, &options.eliminate_duplicate);
      password = zpf_extract_text(chosen, ZPF_E_PASSWORD);
      options.password = password.empty() ? nullptr : password.c_str();
      int64_t split = 0;
      zpf_extract_get(chosen, ZPF_E_SPLIT, &split);
      const std::string directory = zpf_extract_text(chosen, ZPF_E_DIRECTORY),
                        name = zpf_extract_text(chosen, ZPF_E_NAME);
      // The fields read as upstream reads them, a relative folder against the
      // proposal; a '*' in them is each archive's name, which the core fills
      // in once that archive has opened.
      int64_t r = ZPFM_OK;
      given = zpfSizedString(
          [&](char *out, int64_t capacity) {
            return zpf_extract_destination(step.path, directory.c_str(), split ? name.c_str() : nullptr, out,
                                           capacity);
          },
          &r);
      if (r != ZPFM_OK) {
        zpfBox(parent, title, zpfEngineError(r));
        return r;
      }
      return ZPF_PLAN_OK;
    }
    // Without the dialog, upstream's defaults; Extract to "name/" removes a
    // duplicated root folder unless the 7-Zip options turn it off.
    if (!dialogued)
      options.eliminate_duplicate = step.flags & ZPF_EXTRACT_PLAN_ELIM_DUP ? 1 : 0;
    // The folder Extract to "name/" makes beneath the destination, never
    // through a link: in a view the view's, made on the worker, as the core
    // makes every extraction's folder; one archive's own.
    const char *leaf = *step.name ? step.name : nullptr;
    if (retained)
      return run([&](const ZpfmUpdateCallbacks *events) {
        return zpf_operation_read_extract_into(retained.get(), items.data(), int64_t(items.size()), step.path,
                                               leaf, &options, events);
      });
    // One operation for all the archives, as upstream runs them: one that
    // does not open is listed and the next is extracted, and each folder is
    // made only once its archive has opened.
    std::vector<std::string> joined;
    for (const auto &name : names)
      joined.push_back(archives ? name : folder + (folder.empty() || folder.back() != '/' ? "/" : "") + name);
    std::vector<const char *> paths;
    for (const auto &archive : joined)
      paths.push_back(archive.c_str());
    return run([&](const ZpfmUpdateCallbacks *events) {
      std::string scratch;
      return zpf_extract_batch_text(paths.data(), int64_t(paths.size()), step.path, leaf ? &leaf : nullptr,
                                    &options, events, zpfTextLookup, &scratch);
    });
  };
  // The plan's steps, as the core gives them (zpf_command_plan): the panel
  // is listed again, its marks and focus kept, unless it has
  // since shown another folder (writes may leave output even after a
  // cancel); a refresh that fails keeps the rows, said stale in the panel's
  // status line.
  // The desktop's archives are the plan's items (zpfm_command_plan.h).
  std::string scratch;
  const ZpfPlanInput input =
      archives ? ZpfPlanInput{0,       nullptr,      nullptr,
                              0,       nullptr,      nullptr,
                              ZPFM_OK, items.data(), int64_t(items.size())}
               : ZpfPlanInput{0, shown, nullptr, 0, folder.c_str(), nullptr, ZPFM_OK, nullptr, 0};
  ZpfCommandPlan *plan = nullptr;
  ZpfPlanStep step{};
  int64_t r = zpf_command_plan(symbol, &input, zpfTextLookup, &scratch, &plan, &step);
  while (r == ZPFM_OK && step.kind != ZPF_PLAN_DONE) {
    int64_t result = ZPFM_OK;
    std::string given;
    bool gave = false;
    if (step.kind != ZPF_PLAN_LIST) {
      result = perform(step, given);
      gave = step.kind == ZPF_PLAN_DIALOG && result == ZPF_PLAN_OK;
    } else if (panel->folder() == shown && panel->identity() == retained) {
      std::string error;
      panel->refresh(&error);
    }
    r = zpf_command_plan_next(plan, result, gave ? given.c_str() : nullptr, zpfTextLookup, &scratch, &step);
  }
  zpf_command_plan_free(plan);
  if (r != ZPFM_OK)
    zpfBox(parent, title, zpfEngineError(r));
}
