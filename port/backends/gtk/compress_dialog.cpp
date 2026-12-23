// The Add to Archive dialog, its Options dialog and Add's command, as Qt's
// compress_dialog.cpp and zpfAddItems in its sevenzip_menu.cpp.
#include "compress_dialog.h"

#include "../../abi/archive/zpfm_compression_progress.h"
#include "../../abi/commands/zpfm_command_plan.h"
#include "../../abi/linux/zpfm_linux_process.h"
#include "../../abi/naming/zpfm_naming.h"
#include "../../abi/parts/zpfm_file_parts.h"
#include "../../abi/scratch/zpfm_scratch.h"
#include "../../abi/transfer/zpfm_transfer_target.h"
#include "../../core/os/fatal_exit.hpp"
#include "localisation.h"
#include "menu_bar.h"
#include "message.h"
#include "os_names.h"
#include "panel.h"
#include "progress_window.h"
#include "seams.h"

#include <glib-unix.h>

#include <algorithm>
#include <climits>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <vector>

namespace {
const char *const ids[ZPF_C_FIELD_COUNT] = {"format", "level",   "method",       "dictionary", "word",
                                            "solid",  "threads", "memory_limit", "cipher"};

// A field's whole text, a NUL too, as its buffer holds it (GTK's own text
// ends at one); whether it holds none.
bool fieldText(GtkWidget *entry, std::string &out) {
  GtkEntryBuffer *buffer = gtk_entry_get_buffer(GTK_ENTRY(entry));
  out.assign(gtk_entry_buffer_get_text(buffer), gtk_entry_buffer_get_bytes(buffer));
  return out.find('\0') == std::string::npos;
}

// The words of an Add check (zpf_compress_check_text): part 0 the title, 1
// the message; model and draft NULL for an
// incorrect archive path refused before there is a draft.
std::string checkText(const zpf_compress *model, const ZpfCompressDraft *draft, int64_t check, int64_t part) {
  std::string scratch;
  return zpfSizedString([&](char *out, int64_t capacity) {
    return zpf_compress_check_text(model, draft, check, part, zpfTextLookup, &scratch, out, capacity);
  });
}

// OK's checks and questions in the core's order (upstream's, then 7zpfm's
// own), for draft over parent: true once they are past; a refusal is said,
// and a question answered anything but Yes stops there. quick: Add to
// "name.7z", whose questions are Yes and No, Yes by default where the core
// says so.
bool passChecks(GtkWindow *parent, const zpf_compress *model, const ZpfCompressDraft &draft, bool quick) {
  const std::string title = zpfTr("Add to Archive");
  for (int64_t from = 0;;) {
    ZpfCompressStep step{};
    if (const int64_t r = zpf_compress_check(model, &draft, from, &step)) {
      zpfBox(parent, title, zpfEngineError(r));
      return false;
    }
    if (step.kind == ZPF_COMPRESS_DONE)
      return true;
    const std::string heading = checkText(model, &draft, step.check, 0),
                      message = checkText(model, &draft, step.check, 1);
    if (step.kind == ZPF_COMPRESS_REFUSE) {
      zpfBox(parent, heading, message);
      return false;
    }
    // Yes, No and Cancel, Yes by default; without Cancel, Escape is No. Qt's
    // own warning (confirmCompression) is Yes and No, No by default.
    const bool yes =
        quick ? zpfAsk(parent, heading, message, {zpfTr("&Yes"), zpfTr("&No")}, step.yes ? 0 : 1, 1) == 0
        : step.yes
            ? zpfAsk(parent, heading, message,
                     step.cancel ? std::vector<std::string>{zpfTr("&Yes"), zpfTr("&No"), zpfTr("&Cancel")}
                                 : std::vector<std::string>{zpfTr("&Yes"), zpfTr("&No")},
                     0, step.cancel ? 2 : 1) == 0
            : zpfAsk(parent, heading, message, {zpfTr("&Yes"), zpfTr("&No")}, 1, 1) == 0;
    if (!yes)
      return false;
    from = step.check + 1;
  }
}

// A list of texts below an editable combo's entry (G-01): a row each, as
// the Extract dialog's folder list.
GtkWidget *rowsOf(GtkStringList *texts, const char *name) {
  GtkSingleSelection *selection = gtk_single_selection_new(G_LIST_MODEL(g_object_ref(texts)));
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
                       auto *text = GTK_STRING_OBJECT(gtk_list_item_get_item(GTK_LIST_ITEM(item)));
                       gtk_label_set_text(GTK_LABEL(gtk_list_item_get_child(GTK_LIST_ITEM(item))),
                                          gtk_string_object_get_string(text));
                     });
                   }),
                   nullptr);
  GtkWidget *list = gtk_list_view_new(GTK_SELECTION_MODEL(selection), rows);
  gtk_widget_set_name(list, name);
  gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(list), TRUE);
  return list;
}
// The entry and its list's button, drawn as one control (upstream's
// CBS_DROPDOWN combo: nothing typed listed); *button the menu button.
GtkWidget *comboOf(GtkWidget *entry, GtkWidget *list, const char *buttonName, GtkWidget **button) {
  GtkWidget *combo = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class(combo, "linked");
  *button = gtk_menu_button_new();
  gtk_widget_set_name(*button, buttonName);
  gtk_widget_set_focusable(*button, FALSE);
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 300);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
  GtkWidget *popover = gtk_popover_new();
  gtk_popover_set_child(GTK_POPOVER(popover), scroll);
  gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
  gtk_menu_button_set_popover(GTK_MENU_BUTTON(*button), popover);
  gtk_box_append(GTK_BOX(combo), entry);
  gtk_box_append(GTK_BOX(combo), *button);
  return combo;
}
GtkWidget *captioned(const char *id, const std::string &text, GtkWidget *target) {
  GtkWidget *label = gtk_label_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr(text.c_str())).c_str());
  gtk_widget_set_name(label, id);
  gtk_label_set_xalign(GTK_LABEL(label), 0);
  if (target)
    gtk_label_set_mnemonic_widget(GTK_LABEL(label), target);
  return label;
}
GtkWidget *frameOf(const char *id, const std::string &title, GtkWidget **inner) {
  GtkWidget *frame = gtk_frame_new(zpfTr(title.c_str()).c_str());
  gtk_widget_set_name(frame, id);
  *inner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_margin_start(*inner, 6);
  gtk_widget_set_margin_end(*inner, 6);
  gtk_widget_set_margin_top(*inner, 6);
  gtk_widget_set_margin_bottom(*inner, 6);
  gtk_frame_set_child(GTK_FRAME(frame), *inner);
  return frame;
}
GtkWidget *checkOf(const char *id, const char *text) {
  GtkWidget *box = gtk_check_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr(text)).c_str());
  gtk_widget_set_name(box, id);
  return box;
}
GtkWidget *entryOf(const char *id) {
  GtkWidget *entry = gtk_entry_new();
  gtk_widget_set_name(entry, id);
  // A path or a parameter reads left to right whatever the language.
  gtk_widget_set_direction(entry, GTK_TEXT_DIR_LTR);
  gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
  return entry;
}
GtkWidget *dropDownOf(const char *id, const std::vector<std::string> &words) {
  std::vector<const char *> shown;
  for (const auto &word : words)
    shown.push_back(word.c_str());
  shown.push_back(nullptr);
  GtkWidget *down = gtk_drop_down_new_from_strings(shown.data());
  gtk_widget_set_name(down, id);
  return down;
}
} // namespace

ZpfGtkCompress::ZpfGtkCompress(const std::string &archive, bool single, const std::string &original,
                               bool email, const ZpfEngineLink *link, GtkWindow *parent, int64_t cpus,
                               int64_t ram)
    : parent_(parent), link_(link), email_(email), original_(single ? original : std::string()) {
  // The model out of memory, outside any operation: the fatal exit (zpfFatal).
  if (const int opened = zpf_compress_open(ZPF_COMPRESS_ABI_VERSION, cpus, ram, &model_)) {
    if (opened == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    throw std::runtime_error(zpfTr("Compression model unavailable"));
  }
  window_ = GTK_WIDGET(g_object_ref_sink(gtk_window_new()));
  gtk_widget_set_name(window_, "compressDialog");
  // The dialog itself, for the probes that answer it (seams.h's asking).
  g_object_set_data(G_OBJECT(window_), "zpf-compress", this);
  zpfSetWindowTitle(GTK_WINDOW(window_), zpfTr("Add to Archive"));
  gtk_window_set_resizable(GTK_WINDOW(window_), FALSE);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  // The archive's row: its folder, its name with the archives used before,
  // and Browse; the folder and the name as the core splits the proposal
  // (upstream's SetArcPathFields).
  GtkWidget *top = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(top), 6);
  gtk_grid_set_column_spacing(GTK_GRID(top), 6);
  folder_ = gtk_label_new(nullptr);
  gtk_widget_set_name(folder_, "archive_folder");
  gtk_label_set_xalign(GTK_LABEL(folder_), 0);
  gtk_widget_set_direction(folder_, GTK_TEXT_DIR_LTR);
  gtk_grid_attach(GTK_GRID(top), folder_, 1, 0, 2, 1);
  name_ = entryOf("archive");
  gtk_widget_set_hexpand(name_, TRUE);
  gtk_editable_set_width_chars(GTK_EDITABLE(name_), 40);
  archives_ = gtk_string_list_new(nullptr);
  GtkWidget *archiveRows = rowsOf(archives_, "archiveRows");
  g_signal_connect(archiveRows, "activate", G_CALLBACK(+[](GtkListView *, guint position, gpointer self) {
                     zpfBarrier([&] {
                       auto &d = *static_cast<ZpfGtkCompress *>(self);
                       if (position >= g_list_model_get_n_items(G_LIST_MODEL(d.archives_)))
                         return;
                       // As upstream's CBN_SELCHANGE: the format the archive's
                       // extension names (ArcPath_WasChanged), then its folder
                       // and name (SetArcPathFields).
                       const std::string path = gtk_string_list_get_string(d.archives_, position);
                       int64_t format = -1;
                       if (zpf_compress_format_for_path(d.model_, path.c_str(), &format) == ZPFM_ERR_NO_MEM)
                         throw std::bad_alloc();
                       if (format >= 0)
                         gtk_drop_down_set_selected(GTK_DROP_DOWN(d.fields_[ZPF_C_FORMAT]), guint(format));
                       d.showArchivePath(path);
                       gtk_menu_button_popdown(GTK_MENU_BUTTON(d.archiveList_));
                     });
                   }),
                   this);
  GtkWidget *nameCombo = comboOf(name_, archiveRows, "archiveList", &archiveList_);
  GtkWidget *browser = gtk_button_new_with_label("...");
  gtk_widget_set_name(browser, "browse");
  g_signal_connect(browser, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                     zpfBarrier([&] { static_cast<ZpfGtkCompress *>(self)->browse(); });
                   }),
                   this);
  gtk_grid_attach(GTK_GRID(top), captioned("archive_label", ZPF_TEXT("&Archive:"), name_), 0, 1, 1, 1);
  gtk_grid_attach(GTK_GRID(top), nameCombo, 1, 1, 1, 1);
  gtk_grid_attach(GTK_GRID(top), browser, 2, 1, 1, 1);
  gtk_box_append(GTK_BOX(content), top);
  showArchivePath(archive);
  GtkWidget *columns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 24);
  gtk_widget_set_margin_top(columns, 6);
  // The left column: the compression fields, the memory, the volumes, the
  // parameters and Options.
  GtkWidget *left = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(left), 6);
  gtk_grid_set_column_spacing(GTK_GRID(left), 6);
  gtk_widget_set_hexpand(left, TRUE);
  const char *labels[] = {ZPF_TEXT("Archive &format:"),
                          ZPF_TEXT("Compression &level:"),
                          ZPF_TEXT("Compression &method:"),
                          ZPF_TEXT("&Dictionary size:"),
                          ZPF_TEXT("&Word size:"),
                          ZPF_TEXT("&Solid Block size:"),
                          ZPF_TEXT("Number of CPU &threads:"),
                          ZPF_TEXT("Memory usage for Compressing:"),
                          ZPF_TEXT("&Encryption method:")};
  for (int f = 0; f < ZPF_C_FIELD_COUNT; ++f) {
    // The model keeps the choices of the format left and restores the new
    // one's, as upstream's dialog (zpf_compress_select).
    fields_[size_t(f)] = dropDownOf(ids[f], {});
    gtk_widget_set_hexpand(fields_[size_t(f)], TRUE);
    g_object_set_data(G_OBJECT(fields_[size_t(f)]), "zpf-field", GINT_TO_POINTER(f));
    g_signal_connect(fields_[size_t(f)], "notify::selected", G_CALLBACK(fieldChosen), this);
  }
  for (int f = 0; f <= ZPF_C_MEM_LIMIT; ++f) {
    GtkWidget *label = captioned((std::string(ids[f]) + "_label").c_str(), labels[f], fields_[size_t(f)]);
    gtk_grid_attach(GTK_GRID(left), label, 0, f, 1, 1);
    gtk_grid_attach(GTK_GRID(left), fields_[size_t(f)], 1, f, 1, 1);
    if (f == ZPF_C_MEM_LIMIT)
      memory_ = {fields_[size_t(f)], label};
  }
  GtkWidget *cpu = gtk_label_new(zpf_compress_cpus_text(model_));
  gtk_widget_set_name(cpu, "hardware_threads");
  gtk_grid_attach(GTK_GRID(left), cpu, 2, ZPF_C_THREADS, 1, 1);
  GtkWidget *compressMemory = gtk_label_new(nullptr);
  gtk_widget_set_name(compressMemory, "compress_memory");
  gtk_label_set_xalign(GTK_LABEL(compressMemory), 0);
  gtk_grid_attach(GTK_GRID(left), compressMemory, 0, 8, 3, 1);
  GtkWidget *decompressLabel =
      captioned("decompress_memory_label", ZPF_TEXT("Memory usage for Decompressing:"), nullptr);
  gtk_grid_attach(GTK_GRID(left), decompressLabel, 0, 9, 1, 1);
  GtkWidget *decompressMemory = gtk_label_new(nullptr);
  gtk_widget_set_name(decompressMemory, "decompress_memory");
  gtk_label_set_xalign(GTK_LABEL(decompressMemory), 0);
  gtk_grid_attach(GTK_GRID(left), decompressMemory, 1, 9, 2, 1);
  memory_[2] = compressMemory;
  memory_[3] = decompressMemory;
  memory_[4] = decompressLabel;
  // The volumes: upstream's presets (SplitUtils.cpp) below an empty entry;
  // text after a size's unit is ignored.
  volumes_ = entryOf("volumes");
  presets_ = gtk_string_list_new(nullptr);
  gtk_string_list_append(presets_, "");
  for (int64_t i = 0;; ++i) {
    const std::string preset =
        zpfSizedString([i](char *out, int64_t capacity) { return zpf_volume_size_choice(i, out, capacity); });
    if (preset.empty())
      break;
    gtk_string_list_append(presets_, preset.c_str());
  }
  GtkWidget *volumeRows = rowsOf(presets_, "volumesRows");
  g_signal_connect(volumeRows, "activate", G_CALLBACK(+[](GtkListView *, guint position, gpointer self) {
                     zpfBarrier([&] {
                       auto &d = *static_cast<ZpfGtkCompress *>(self);
                       if (position < g_list_model_get_n_items(G_LIST_MODEL(d.presets_)))
                         gtk_editable_set_text(GTK_EDITABLE(d.volumes_),
                                               gtk_string_list_get_string(d.presets_, position));
                       gtk_menu_button_popdown(GTK_MENU_BUTTON(d.volumesList_));
                     });
                   }),
                   this);
  volumesBox_ = comboOf(volumes_, volumeRows, "volumesList", &volumesList_);
  gtk_grid_attach(GTK_GRID(left), captioned("volumes_label", ZPF_TEXT("Split to &volumes, bytes:"), volumes_),
                  0, 10, 3, 1);
  gtk_grid_attach(GTK_GRID(left), volumesBox_, 0, 11, 3, 1);
  parameters_ = entryOf("parameters");
  gtk_grid_attach(GTK_GRID(left), captioned("parameters_label", ZPF_TEXT("Parameters:"), parameters_), 0, 12,
                  3, 1);
  gtk_grid_attach(GTK_GRID(left), parameters_, 0, 13, 3, 1);
  // The model keeps the text for its format; OK sets it again, and says
  // when it cannot.
  g_signal_connect(parameters_, "changed", G_CALLBACK(+[](GtkEditable *entry, gpointer self) {
                     zpfBarrier([&] {
                       auto &d = *static_cast<ZpfGtkCompress *>(self);
                       if (d.refreshing_)
                         return;
                       // The model out of memory would show its old text
                       // again at a format change, the edit lost: the fatal
                       // exit.
                       std::string text;
                       if (fieldText(GTK_WIDGET(entry), text) &&
                           zpf_compress_set_text(d.model_, ZPF_C_TEXT_PARAMETERS, text.c_str()) ==
                               ZPFM_ERR_NO_MEM)
                         zpf::out_of_memory_exit();
                       d.refresh();
                     });
                   }),
                   this);
  GtkWidget *options = gtk_button_new_with_label(zpfTr("Options").c_str());
  gtk_widget_set_name(options, "options_button");
  g_signal_connect(options, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                     zpfBarrier([&] { static_cast<ZpfGtkCompress *>(self)->editAdvanced(); });
                   }),
                   this);
  gtk_widget_set_halign(options, GTK_ALIGN_START);
  gtk_grid_attach(GTK_GRID(left), options, 0, 14, 1, 1);
  // What the Options dialog sets, as upstream's summary beside the button.
  summary_ = gtk_label_new(nullptr);
  gtk_widget_set_name(summary_, "options_summary");
  gtk_label_set_xalign(GTK_LABEL(summary_), 0);
  gtk_grid_attach(GTK_GRID(left), summary_, 1, 14, 2, 1);
  gtk_box_append(GTK_BOX(columns), left);
  // The right column: the update and path modes, the options and the
  // encryption.
  GtkWidget *right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_hexpand(right, TRUE);
  GtkWidget *modes = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(modes), 6);
  gtk_grid_set_column_spacing(GTK_GRID(modes), 6);
  update_ = dropDownOf("update", {zpfTr("Add and replace files"), zpfTr("Update and add files"),
                                  zpfTr("Freshen existing files"), zpfTr("Synchronize files")});
  gtk_widget_set_hexpand(update_, TRUE);
  path_ =
      dropDownOf("path", {zpfTr("Relative pathnames"), zpfTr("Full pathnames"), zpfTr("Absolute pathnames")});
  gtk_grid_attach(GTK_GRID(modes), captioned("update_label", ZPF_TEXT("&Update mode:"), update_), 0, 0, 1, 1);
  gtk_grid_attach(GTK_GRID(modes), update_, 1, 0, 1, 1);
  gtk_grid_attach(GTK_GRID(modes), captioned("path_label", ZPF_TEXT("Path mode:"), path_), 0, 1, 1, 1);
  gtk_grid_attach(GTK_GRID(modes), path_, 1, 1, 1, 1);
  gtk_box_append(GTK_BOX(right), modes);
  GtkWidget *inner = nullptr;
  GtkWidget *group = frameOf("options_group", ZPF_TEXT("Options"), &inner);
  GtkWidget *sfx = checkOf("sfx", ZPF_TEXT("Create SF&X archive"));
  gtk_widget_set_sensitive(sfx, FALSE);
  gtk_widget_set_tooltip_text(sfx, zpfTr("No portable self-extracting module is available.").c_str());
  // Compress shared files: checked and disabled, in the core's words
  // (O-20, DIVERGENCES.md).
  GtkWidget *shared = checkOf("shared", ZPF_TEXT("Compress shared files"));
  gtk_check_button_set_active(GTK_CHECK_BUTTON(shared), TRUE);
  gtk_widget_set_sensitive(shared, FALSE);
  gtk_widget_set_tooltip_text(shared, zpfFrontendText(ZPF_FRONTEND_TEXT_SHARED_FILES).c_str());
  delete_ = checkOf("delete", ZPF_TEXT("Delete files after compression"));
  for (GtkWidget *box : {sfx, shared, delete_})
    gtk_box_append(GTK_BOX(inner), box);
  gtk_box_append(GTK_BOX(right), group);
  encryption_ = frameOf("encryption", ZPF_TEXT("Encryption"), &inner);
  password_ = entryOf("password");
  gtk_entry_set_visibility(GTK_ENTRY(password_), FALSE);
  gtk_entry_set_input_purpose(GTK_ENTRY(password_), GTK_INPUT_PURPOSE_PASSWORD);
  reenter_ = entryOf("reenter");
  gtk_entry_set_visibility(GTK_ENTRY(reenter_), FALSE);
  gtk_entry_set_input_purpose(GTK_ENTRY(reenter_), GTK_INPUT_PURPOSE_PASSWORD);
  reenterLabel_ = captioned("reenter_label", ZPF_TEXT("Reenter password:"), reenter_);
  gtk_box_append(GTK_BOX(inner), captioned("password_label", ZPF_TEXT("Enter &password:"), password_));
  gtk_box_append(GTK_BOX(inner), password_);
  gtk_box_append(GTK_BOX(inner), reenterLabel_);
  gtk_box_append(GTK_BOX(inner), reenter_);
  showPassword_ = checkOf("show_password", ZPF_TEXT("Show Password"));
  // As upstream's UpdatePasswordControl: the password shown, and the field
  // that repeats it hidden (it is not compared then).
  g_signal_connect(showPassword_, "toggled", G_CALLBACK(+[](GtkCheckButton *box, gpointer self) {
                     zpfBarrier([&] {
                       auto &d = *static_cast<ZpfGtkCompress *>(self);
                       const bool shown = gtk_check_button_get_active(box);
                       zpf_compress_set_flag(d.model_, ZPF_C_FLAG_SHOW_PASSWORD, shown ? 1 : 0);
                       gtk_entry_set_visibility(GTK_ENTRY(d.password_), shown);
                       gtk_widget_set_visible(d.reenter_, !shown);
                       gtk_widget_set_visible(d.reenterLabel_, !shown);
                     });
                   }),
                   this);
  gtk_box_append(GTK_BOX(inner), showPassword_);
  GtkWidget *cipherRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_box_append(GTK_BOX(cipherRow), captioned("cipher_label", labels[ZPF_C_CIPHER], fields_[ZPF_C_CIPHER]));
  gtk_box_append(GTK_BOX(cipherRow), fields_[ZPF_C_CIPHER]);
  gtk_box_append(GTK_BOX(inner), cipherRow);
  headers_ = checkOf("headers", ZPF_TEXT("Encrypt file &names"));
  g_signal_connect(headers_, "toggled", G_CALLBACK(+[](GtkCheckButton *box, gpointer self) {
                     zpfBarrier([&] {
                       auto &d = *static_cast<ZpfGtkCompress *>(self);
                       if (!d.refreshing_)
                         zpf_compress_set_flag(d.model_, ZPF_C_FLAG_ENCRYPT_HEADERS,
                                               gtk_check_button_get_active(box) ? 1 : 0);
                     });
                   }),
                   this);
  gtk_box_append(GTK_BOX(inner), headers_);
  gtk_box_append(GTK_BOX(right), encryption_);
  gtk_box_append(GTK_BOX(columns), right);
  gtk_box_append(GTK_BOX(content), columns);
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_halign(row, GTK_ALIGN_END);
  GtkWidget *ok = gtk_button_new_with_label(zpfTr("OK").c_str());
  gtk_widget_set_name(ok, "ok");
  g_signal_connect(ok, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                     zpfBarrier([&] { static_cast<ZpfGtkCompress *>(self)->accept(); });
                   }),
                   this);
  GtkWidget *cancel = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Cancel")).c_str());
  gtk_widget_set_name(cancel, "cancel");
  g_signal_connect(cancel, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                     zpfBarrier([&] {
                       if (auto *modal = static_cast<ZpfGtkCompress *>(self)->modal_)
                         modal->finishWith(0);
                     });
                   }),
                   this);
  // Help: Add's page (zpf_help_text), over the dialog.
  GtkWidget *help = gtk_button_new_with_label(zpfTr("Help").c_str());
  gtk_widget_set_name(help, "help");
  g_signal_connect(help, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                     zpfBarrier(
                         [&] { zpfShowHelp(static_cast<ZpfGtkCompress *>(self)->window(), ZPF_HELP_ADD); });
                   }),
                   this);
  gtk_box_append(GTK_BOX(row), ok);
  gtk_box_append(GTK_BOX(row), cancel);
  gtk_box_append(GTK_BOX(row), help);
  gtk_box_append(GTK_BOX(content), row);
  gtk_window_set_child(GTK_WINDOW(window_), content);
  gtk_window_set_default_widget(GTK_WINDOW(window_), ok);
  zpfEscapeCloses(GTK_WINDOW(window_));
  // gzip, bzip2 and xz name the archive after the one file; Compress and
  // email offers no volumes (ZPF_C_FLAG_EMAIL).
  const int singled = zpf_compress_set_single_file(model_, single ? 1 : 0);
  if (singled == ZPFM_ERR_NO_MEM)
    throw std::bad_alloc();
  if (singled || (email_ && zpf_compress_set_flag(model_, ZPF_C_FLAG_EMAIL, 1)))
    throw std::runtime_error(zpfTr("Compression model unavailable"));
  if (email_)
    gtk_widget_set_visible(volumesBox_, FALSE);
  // The remembered choices, as upstream's dialog reads them (each value on
  // its own). Without a store each format still keeps its choices while
  // the dialog is open.
  const ZpfCompressSettingsGet none = [](const char *, int64_t, ZpfmSetting *, char *, int64_t) -> int64_t {
    return ZPFM_ERR_NOT_FOUND;
  };
  const ZpfCompressSettingsGet get =
      link_ && ZPF_HAS(link_, settings_get) ? ZPF_CALL(link_, settings_get) : none;
  if (zpf_compress_load(model_, get) == ZPFM_ERR_NO_MEM)
    throw std::bad_alloc();
  // The archives used before (Compression/ArcHistory), listed below the
  // proposed name, which stays the text.
  if (link_ && ZPF_HAS(link_, settings_get) && ZPF_HAS(link_, settings_set)) {
    if (zpf_history_load(get, ZPF_HISTORY_ARCHIVE, &history_) == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    for (int64_t i = 0; i < zpf_history_count(history_); ++i)
      gtk_string_list_append(archives_, zpf_history_entry(history_, i));
  }
  refreshing_ = true;
  gtk_editable_set_text(GTK_EDITABLE(parameters_), zpf_compress_text(model_, ZPF_C_TEXT_PARAMETERS));
  gtk_check_button_set_active(GTK_CHECK_BUTTON(headers_),
                              zpf_compress_flag(model_, ZPF_C_FLAG_ENCRYPT_HEADERS) == 1);
  refreshing_ = false;
  gtk_check_button_set_active(GTK_CHECK_BUTTON(showPassword_),
                              zpf_compress_flag(model_, ZPF_C_FLAG_SHOW_PASSWORD) == 1);
  formatChanged({});
  gtk_widget_grab_focus(name_);
}

ZpfGtkCompress::~ZpfGtkCompress() {
  if (browsing_) {
    g_cancellable_cancel(browsing_);
    g_object_unref(browsing_);
  }
  gtk_window_destroy(GTK_WINDOW(window_));
  g_object_unref(window_);
  g_object_unref(archives_);
  g_object_unref(presets_);
  zpf_history_free(history_);
  zpf_compress_close(model_);
}

bool ZpfGtkCompress::run() {
  ZpfGtkModal modal(0);
  modal_ = &modal;
  const int answer = modal.run(window(), parent_);
  modal_ = nullptr;
  return answer == 1;
}

void ZpfGtkCompress::fieldChosen(GObject *down, GParamSpec *, gpointer self) {
  zpfBarrier([&] {
    auto &d = *static_cast<ZpfGtkCompress *>(self);
    const guint at = gtk_drop_down_get_selected(GTK_DROP_DOWN(down));
    if (d.refreshing_ || at == GTK_INVALID_LIST_POSITION)
      return;
    const int field = GPOINTER_TO_INT(g_object_get_data(down, "zpf-field"));
    // The choice the model holds already is none: GTK tells of the
    // selection again once refresh has given the drop-down its new list.
    int64_t count = 0, selected = 0, enabled = 0;
    zpf_compress_field(d.model_, field, &count, &selected, &enabled);
    if (int64_t(at) == selected)
      return;
    const std::string previous = d.fieldChoice(ZPF_C_FORMAT);
    const int chosen = zpf_compress_select(d.model_, field, int64_t(at));
    // The model out of memory keeps its old choice, which OK would build
    // from under the one the drop-down shows: the fatal exit.
    if (chosen == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
    if (!chosen) {
      d.refresh();
      if (field == ZPF_C_FORMAT)
        d.formatChanged(previous);
    }
  });
}

void ZpfGtkCompress::refresh() {
  refreshing_ = true;
  for (int f = 0; f < ZPF_C_FIELD_COUNT; ++f) {
    int64_t count = 0, selected = 0, enabled = 0;
    zpf_compress_field(model_, f, &count, &selected, &enabled);
    std::vector<std::string> captions;
    for (int64_t i = 0; i < count; ++i) {
      std::string scratch;
      captions.push_back(zpfSizedString([&](char *out, int64_t capacity) {
        return zpf_compress_choice_text(model_, f, i, zpfTextLookup, &scratch, out, capacity);
      }));
    }
    // The drop-down's own list, changed in place and only where it differs:
    // a list replaced while its drop-down tells of a selection is used
    // after GTK has freed it.
    GtkWidget *down = fields_[size_t(f)];
    auto *list = GTK_STRING_LIST(gtk_drop_down_get_model(GTK_DROP_DOWN(down)));
    const guint shownCount = g_list_model_get_n_items(G_LIST_MODEL(list));
    bool same = shownCount == captions.size();
    for (guint i = 0; same && i < shownCount; ++i)
      same = captions[i] == gtk_string_list_get_string(list, i);
    if (!same) {
      std::vector<const char *> texts;
      for (const auto &caption : captions)
        texts.push_back(caption.c_str());
      texts.push_back(nullptr);
      gtk_string_list_splice(list, 0, shownCount, texts.data());
    }
    const guint at = selected >= 0 && selected < count ? guint(selected) : GTK_INVALID_LIST_POSITION;
    if (gtk_drop_down_get_selected(GTK_DROP_DOWN(down)) != at)
      gtk_drop_down_set_selected(GTK_DROP_DOWN(down), at);
    gtk_widget_set_sensitive(down, enabled != 0);
  }
  refreshing_ = false;
  const zpf_compress_info shown = info();
  gtk_label_set_text(GTK_LABEL(memory_[2]), shown.compress_text ? shown.compress_text : "");
  gtk_label_set_text(GTK_LABEL(memory_[3]), shown.decompress_text ? shown.decompress_text : "");
  for (GtkWidget *w : memory_)
    gtk_widget_set_visible(w, (shown.caps & ZPF_C_MEMORY) != 0);
  // What the format offers, from the core (volumes, update modes: every
  // format offers both, as upstream's dialog). The path mode is offered for
  // every format, as upstream's dialog offers it.
  gtk_widget_set_sensitive(volumes_, (shown.caps & ZPF_C_VOLUMES) != 0);
  gtk_widget_set_sensitive(volumesList_, (shown.caps & ZPF_C_VOLUMES) != 0);
  if (!(shown.caps & ZPF_C_VOLUMES))
    gtk_editable_set_text(GTK_EDITABLE(volumes_), "");
  // As upstream's, the update mode stays as chosen while splitting.
  const int64_t modes = zpf_compress_update_modes(model_);
  gtk_widget_set_sensitive(update_, modes != 1);
  const guint mode = gtk_drop_down_get_selected(GTK_DROP_DOWN(update_));
  if (modes == 1 || mode == GTK_INVALID_LIST_POSITION || !(modes & (INT64_C(1) << mode)))
    gtk_drop_down_set_selected(GTK_DROP_DOWN(update_), 0);
  // A format that cannot encrypt disables the passwords and keeps them, as
  // upstream's FormatChanged; the run takes none for it. Encrypt file names
  // keeps its choice for a format that can (upstream's EncryptHeaders); a
  // format that cannot hides it.
  gtk_widget_set_sensitive(encryption_, (shown.caps & ZPF_C_ENCRYPT) != 0);
  gtk_widget_set_visible(headers_, (shown.caps & ZPF_C_HEADERS) != 0);
  gtk_widget_set_sensitive(headers_, (shown.caps & ZPF_C_HEADERS) != 0);
  showOptions();
}

// The archive's name after a format change, as upstream's SetArchiveName2
// (shared core rule); the format's own Parameters text and Options choices
// (the model's) are shown. previous is empty when the dialog opens: the
// proposal (made for 7z) gives its stem, as 7zFM proposes the name without
// an extension (CreateArchiveName); a name of another extension is the
// caller's own and is kept.
void ZpfGtkCompress::formatChanged(const std::string &previous) {
  refreshing_ = true;
  gtk_editable_set_text(GTK_EDITABLE(parameters_), zpf_compress_text(model_, ZPF_C_TEXT_PARAMETERS));
  refreshing_ = false;
  refresh();
  std::string shown;
  if (!fieldText(name_, shown))
    return;
  if (previous.empty()) {
    const std::string suffix = std::string(".") + zpf_archive_extension("7z");
    if (shown.size() < suffix.size() ||
        g_ascii_strcasecmp(shown.c_str() + shown.size() - suffix.size(), suffix.c_str()) != 0)
      return;
    shown.resize(shown.size() - suffix.size());
  }
  const char *one = original_.empty() ? nullptr : original_.c_str();
  const std::string renamed = zpfSizedString([&](char *out, int64_t capacity) {
    return zpf_compress_archive_name(model_, shown.c_str(), previous.empty() ? nullptr : previous.c_str(),
                                     one, out, capacity);
  });
  if (!renamed.empty())
    gtk_editable_set_text(GTK_EDITABLE(name_), renamed.c_str());
}

// The summary beside Options (the core's, upstream's notation).
void ZpfGtkCompress::showOptions() {
  gtk_label_set_text(GTK_LABEL(summary_), zpfSizedString([this](char *out, int64_t capacity) {
                                            return zpf_compress_options_text(model_, out, capacity);
                                          }).c_str());
}

// An archive picked from the history or with Browse in the fields, once its
// format is selected: its folder and name (zpf_compress_path_parts,
// upstream's SetArcPathFields).
void ZpfGtkCompress::showArchivePath(const std::string &path) {
  const auto part = [&](int64_t which) {
    return zpfSizedString([&](char *out, int64_t capacity) {
      return zpf_compress_path_parts(path.c_str(), which, out, capacity);
    });
  };
  gtk_label_set_text(GTK_LABEL(folder_), part(0).c_str());
  gtk_editable_set_text(GTK_EDITABLE(name_), part(1).c_str());
}

std::string ZpfGtkCompress::fieldChoice(int field) const {
  int64_t count = 0, selected = 0, enabled = 0;
  zpf_compress_field(model_, field, &count, &selected, &enabled);
  const char *chosen = zpf_compress_choice(model_, field, selected);
  return chosen ? chosen : "";
}

zpf_compress_info ZpfGtkCompress::info() const {
  zpf_compress_info value{};
  zpf_compress_info_get(model_, &value);
  return value;
}

ZpfArchiveAdvanced ZpfGtkCompress::advanced(int64_t *storeLinks) const {
  ZpfArchiveAdvanced value{1, sizeof(ZpfArchiveAdvanced), 0, 0, 0, 0, 0, 0, 0, 0, 0, nullptr, nullptr};
  int64_t links = 0;
  zpf_compress_advanced(model_, &value, &links);
  if (storeLinks)
    *storeLinks = links;
  value.delete_sources = gtk_check_button_get_active(GTK_CHECK_BUTTON(delete_)) ? 1 : 0;
  value.path_mode = int64_t(gtk_drop_down_get_selected(GTK_DROP_DOWN(path_)));
  return value;
}

int64_t ZpfGtkCompress::updateMode() const {
  return int64_t(gtk_drop_down_get_selected(GTK_DROP_DOWN(update_)));
}

bool ZpfGtkCompress::volumes(std::string &out) const {
  return fieldText(volumes_, out);
}

bool ZpfGtkCompress::password(std::string &out) const {
  return fieldText(password_, out);
}

std::string ZpfGtkCompress::archivePath(int64_t *failure, bool withExtension) const {
  const char *extension = withExtension ? zpf_archive_extension(fieldChoice(ZPF_C_FORMAT).c_str()) : "";
  const std::string folder = gtk_label_get_text(GTK_LABEL(folder_));
  std::string name;
  int64_t r = fieldText(name_, name) ? ZPFM_OK : ZPFM_ERR_TEXT_NUL;
  if (failure)
    *failure = r;
  if (r != ZPFM_OK || !extension)
    return {};
  // The core's length convention (zpfLengthString).
  std::string out = zpfLengthString(
      [&](char *path, int64_t capacity) {
        return zpf_archive_final_path(folder.c_str(), name.c_str(), extension, path, capacity);
      },
      &r);
  if (failure)
    *failure = r;
  return r == ZPFM_OK ? out : std::string();
}

void ZpfGtkCompress::accept() {
  const std::string title = zpfTr("Add to Archive");
  // The Parameters text the checks read is the field's.
  std::string parameters;
  if (!fieldText(parameters_, parameters)) {
    zpfBox(window(), title, zpfEngineError(ZPFM_ERR_TEXT_NUL));
    return;
  }
  if (zpf_compress_set_text(model_, ZPF_C_TEXT_PARAMETERS, parameters.c_str()))
    zpf::out_of_memory_exit();
  // The dialog's fields as the core's checks read them. The passwords go
  // with their lengths, so the core refuses a NUL in one in its own words;
  // another typed field holding a NUL is refused here.
  std::string password, reenter, name, volumes;
  fieldText(password_, password);
  fieldText(reenter_, reenter);
  const std::string folder = gtk_label_get_text(GTK_LABEL(folder_));
  if (!fieldText(name_, name) || (!email_ && !fieldText(volumes_, volumes))) {
    zpfBox(window(), title, zpfEngineError(ZPFM_ERR_TEXT_NUL));
    return;
  }
  const ZpfCompressDraft draft{ZPF_COMPRESS_ABI_VERSION,
                               sizeof(ZpfCompressDraft),
                               folder.c_str(),
                               name.c_str(),
                               password.c_str(),
                               reenter.c_str(),
                               int64_t(password.size()),
                               int64_t(reenter.size()),
                               volumes.c_str(),
                               updateMode(),
                               gtk_check_button_get_active(GTK_CHECK_BUTTON(delete_)) ? 1 : 0,
                               email_ ? ZPF_COMPRESS_EMAIL : ZPF_COMPRESS_DIALOG};
  if (!passChecks(window(), model_, draft, false))
    return;
  // As upstream's dialog ignores the result of saving its choices
  // (CompressDialog.cpp), a failed save does not stop the compression; one
  // out of memory ends 7zpfm (zpfFatal), as the history's does. The
  // archive's path, as typed, goes first in the history.
  if (link_ && ZPF_HAS(link_, settings_set)) {
    if (zpf_compress_save(model_, ZPF_CALL(link_, settings_set)) == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    if (history_ && zpf_history_save_archive(ZPF_CALL(link_, settings_set), history_, folder.c_str(),
                                             name.c_str()) == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
  }
  if (modal_)
    modal_->finishWith(1);
}

// Upstream's Browse (OnButtonSetArchive): an incorrect archive path is
// reported first; GTK's save chooser starts at the name as typed, made
// whole. GtkFileDialog never gives back the filter chosen (gtkfiledialog.c's
// response_cb, at GTK 4.14 and in GTK's main): of the core's filters (each
// format's, every format's archives, all files) it offers only the two whose
// result does not depend on the filter, every format's archives first, opened
// with, and take reads the name as all files' filter does; upstream's format
// filters are not offered (DIVERGENCES.md, "Browse offers no format's
// filter"). GTK's chooser asks before it replaces a file, where
// upstream's does not (DIVERGENCES.md, G-05). The probe build may answer the
// chooser (seams.h's choosing).
void ZpfGtkCompress::browse() {
  int64_t failure = 0;
  const std::string start = archivePath(&failure, false);
  if (start.empty()) {
    zpfBox(window(), zpfTr("Add to Archive"),
           failure == ZPFM_ERR_NO_MEM || failure == ZPFM_ERR_TEXT_NUL
               ? zpfEngineError(failure)
               : checkText(nullptr, nullptr, ZPF_COMPRESS_CHECK_PATH, 1));
    return;
  }
  if (browsing_) {
    g_cancellable_cancel(browsing_);
    g_object_unref(browsing_);
  }
  browsing_ = g_cancellable_new();
  g_object_set_data(G_OBJECT(browsing_), "zpf-dialog", this);
  int64_t count = 0, initial = 0;
  zpf_compress_browse_filters(model_, &count, &initial);
  GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
  for (int64_t i = std::max<int64_t>(count - 2, 0); i < count; ++i) {
    std::string scratch;
    const auto text = [&](int64_t part) {
      return zpfSizedString([&](char *out, int64_t capacity) {
        return zpf_compress_browse_filter_text(model_, i, part, zpfTextLookup, &scratch, out, capacity);
      });
    };
    GtkFileFilter *filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, text(0).c_str());
    const std::string patterns = text(1);
    for (size_t at = 0; at < patterns.size();) {
      const size_t end = std::min(patterns.find(' ', at), patterns.size());
      if (end > at)
        gtk_file_filter_add_pattern(filter, patterns.substr(at, end - at).c_str());
      at = end + 1;
    }
    g_list_store_append(filters, filter);
    g_object_unref(filter);
  }
  GtkFileDialog *chooser = gtk_file_dialog_new();
  gtk_file_dialog_set_title(chooser, zpfTr("Browse").c_str());
  gtk_file_dialog_set_modal(chooser, TRUE);
  gtk_file_dialog_set_filters(chooser, G_LIST_MODEL(filters));
  if (auto *archives = GTK_FILE_FILTER(g_list_model_get_item(G_LIST_MODEL(filters), 0))) {
    gtk_file_dialog_set_default_filter(chooser, archives);
    g_object_unref(archives);
  }
  g_object_unref(filters);
  const auto part = [&](int64_t which) {
    return zpfSizedString([&](char *out, int64_t capacity) {
      return zpf_compress_path_parts(start.c_str(), which, out, capacity);
    });
  };
  const std::string folder = part(0), name = part(1);
  if (!folder.empty()) {
    GFile *at = g_file_new_for_path(zpfNative(folder.c_str()).c_str());
    gtk_file_dialog_set_initial_folder(chooser, at);
    g_object_unref(at);
  }
  gtk_file_dialog_set_initial_name(chooser, name.c_str());
  GFile *probed = nullptr;
  if (zpfGtkSeams().choosing && zpfGtkSeams().choosing(chooser, &probed)) {
    if (probed) {
      take(probed);
      g_object_unref(probed);
    }
    g_object_unref(chooser);
    return;
  }
  gtk_file_dialog_save(chooser, window(), browsing_, browsed, g_object_ref(browsing_));
}

// The archive chosen with Browse, its path the system's bytes taken as text,
// as upstream takes it with all files' filter: the format its extension
// names (ArcPath_WasChanged) selected first, then its folder and name shown.
// One with no local path is said, the fields kept.
void ZpfGtkCompress::take(GFile *chosen) {
  std::string path;
  if (!zpfChosenPath(window(), zpfTr("Add to Archive"), chosen, &path))
    return;
  int64_t count = 0, initial = 0;
  zpf_compress_browse_filters(model_, &count, &initial);
  int64_t format = -1, r = ZPFM_OK;
  const std::string picked = zpfSizedString(
      [&](char *out, int64_t capacity) {
        return zpf_compress_browse_path(model_, path.c_str(), count - 1, &format, out, capacity);
      },
      &r);
  if (r == ZPFM_ERR_NO_MEM)
    throw std::bad_alloc();
  if (!picked.empty()) {
    if (format >= 0)
      gtk_drop_down_set_selected(GTK_DROP_DOWN(fields_[ZPF_C_FORMAT]), guint(format));
    showArchivePath(picked);
  }
}

void ZpfGtkCompress::browsed(GObject *chooser, GAsyncResult *result, gpointer cancellable) {
  zpfBarrier([&] {
    GError *error = nullptr;
    GFile *chosen = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(chooser), result, &error);
    // A window gone first cancelled the chooser: nothing is left to fill.
    auto *dialog =
        g_cancellable_is_cancelled(G_CANCELLABLE(cancellable))
            ? nullptr
            : static_cast<ZpfGtkCompress *>(g_object_get_data(G_OBJECT(cancellable), "zpf-dialog"));
    if (dialog && chosen) {
      dialog->take(chosen);
    } else if (dialog && error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
               !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED)) {
      // A chooser that could not show is said, in the toolkit's words.
      zpfBox(dialog->window(), zpfTr("Add to Archive"), error->message);
    }
    if (chosen)
      g_object_unref(chosen);
    if (error)
      g_error_free(error);
    g_object_unref(chooser);
    g_object_unref(cancellable);
  });
}

// ------------------------------------------------------- the Options dialog

namespace {
// The Options dialog's state while it shows: the choices being edited, the
// controls by ZPF_OPT_*, and the precisions its list offers.
struct Advanced {
  zpf_compress *model;
  ZpfCompressOptions edited{};
  ZpfCompressOptionsView view{};
  std::array<GtkWidget *, ZPF_OPT_COUNT> controls{};
  GtkWidget *precision = nullptr, *ntfs = nullptr;
  std::vector<int64_t> precisions;
  bool showing = false;
  // What the dialog shows for the choices as they are now.
  void show() {
    if (zpf_compress_options_view(model, &edited, &view))
      throw std::runtime_error(zpfTr("Compression model unavailable"));
    showing = true;
    for (int control = 0; control < ZPF_OPT_COUNT; ++control) {
      GtkWidget *c = controls[size_t(control)];
      const int64_t bit = INT64_C(1) << control;
      gtk_widget_set_visible(c, (view.shown & bit) != 0);
      gtk_widget_set_sensitive(c, (view.enabled & bit) != 0);
      if (GTK_IS_CHECK_BUTTON(c))
        gtk_check_button_set_active(GTK_CHECK_BUTTON(c), (view.checked & bit) != 0);
    }
    gtk_widget_set_sensitive(precision, (view.enabled & (INT64_C(1) << ZPF_OPT_PRECISION)) != 0);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(precision), view.precision_selected >= 0
                                                             ? guint(view.precision_selected)
                                                             : GTK_INVALID_LIST_POSITION);
    gtk_widget_set_visible(
        ntfs, (view.shown & ((INT64_C(1) << ZPF_OPT_SYM_LINKS) | (INT64_C(1) << ZPF_OPT_HARD_LINKS) |
                             (INT64_C(1) << ZPF_OPT_ALT_STREAMS) | (INT64_C(1) << ZPF_OPT_SECURITY))) != 0);
    showing = false;
  }
  // A click as the core takes it, then the dialog shown again.
  void edit(int control, int64_t value) {
    if (zpf_compress_options_edit(model, &edited, control, value))
      throw std::runtime_error(zpfTr("Compression model unavailable"));
    show();
  }
};
// A text of the core's for the Options dialog, in the user's words.
template <typename Fn> std::string optionsText(Fn text) {
  std::string scratch;
  return zpfSizedString([&](char *out, int64_t capacity) { return text(&scratch, out, capacity); });
}
} // namespace

void ZpfGtkCompress::editAdvanced() {
  Advanced state;
  state.model = model_;
  state.edited.struct_size = sizeof state.edited;
  state.view.struct_size = sizeof state.view;
  if (zpf_compress_options(model_, &state.edited))
    throw std::runtime_error(zpfTr("Compression model unavailable"));
  GtkWidget *dialog = GTK_WIDGET(g_object_ref_sink(gtk_window_new()));
  gtk_widget_set_name(dialog, "advancedOptions");
  zpfSetWindowTitle(GTK_WINDOW(dialog), zpfTr("Options"));
  gtk_window_set_resizable(GTK_WINDOW(dialog), FALSE);
  GtkWidget *layout = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *links = nullptr;
  state.ntfs = frameOf("advanced_ntfs", ZPF_TEXT("NTFS"), &links);
  gtk_box_append(GTK_BOX(layout), state.ntfs);
  const auto check = [&](int control, const char *id, const char *label, GtkWidget *into,
                         const char *reason = nullptr) {
    GtkWidget *c = gtk_check_button_new_with_label(label == std::string(":") ? label : zpfTr(label).c_str());
    gtk_widget_set_name(c, id);
    if (reason)
      gtk_widget_set_tooltip_text(c, zpfTr(reason).c_str());
    if (into)
      gtk_box_append(GTK_BOX(into), c);
    state.controls[size_t(control)] = c;
    g_object_set_data(G_OBJECT(c), "zpf-option", GINT_TO_POINTER(control));
    g_signal_connect(c, "toggled", G_CALLBACK(+[](GtkCheckButton *box, gpointer at) {
                       zpfBarrier([&] {
                         auto &s = *static_cast<Advanced *>(at);
                         if (!s.showing)
                           s.edit(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(box), "zpf-option")),
                                  gtk_check_button_get_active(box) ? 1 : 0);
                       });
                     }),
                     &state);
    return c;
  };
  check(ZPF_OPT_SYM_LINKS, "advanced_symlinks", ZPF_TEXT("Store symbolic links"), links);
  check(ZPF_OPT_HARD_LINKS, "advanced_hardlinks", ZPF_TEXT("Store hard links"), links);
  check(ZPF_OPT_ALT_STREAMS, "advanced_ads", ZPF_TEXT("Store alternate data streams"), links,
        ZPF_TEXT("Windows alternate data streams are unavailable on Linux."));
  check(
      ZPF_OPT_SECURITY, "advanced_security", ZPF_TEXT("Store file security"), links,
      ZPF_TEXT(
          "Windows security descriptors and POSIX ACL preservation are unavailable. Basic POSIX mode bits are stored where supported."));
  // The line naming what the times apply to (IDT_COMPRESS_TIME_INFO).
  GtkWidget *info =
      gtk_label_new(optionsText([&](std::string *scratch, char *out, int64_t capacity) {
                      return zpf_compress_options_info_text(model_, zpfTextLookup, scratch, out, capacity);
                    }).c_str());
  gtk_widget_set_name(info, "advanced_time_info");
  gtk_label_set_xalign(GTK_LABEL(info), 0);
  gtk_box_append(GTK_BOX(layout), info);
  GtkWidget *times = nullptr;
  GtkWidget *time = frameOf("advanced_time", ZPF_TEXT("Time"), &times);
  gtk_box_append(GTK_BOX(layout), time);
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 6);
  gtk_box_append(GTK_BOX(times), grid);
  // Each row: a set box (":") and its value, as upstream's.
  int at = 0;
  const auto row = [&](int set, int value, const char *id, GtkWidget *shown) {
    gtk_grid_attach(GTK_GRID(grid), check(set, (std::string(id) + "_set").c_str(), ":", nullptr), 0, at, 1,
                    1);
    gtk_grid_attach(GTK_GRID(grid), shown, 1, at, 1, 1);
    state.controls[size_t(value)] = shown;
    ++at;
  };
  // The precisions the format lists, in upstream's words.
  if (zpf_compress_options_view(model_, &state.edited, &state.view))
    throw std::runtime_error(zpfTr("Compression model unavailable"));
  std::vector<std::string> words;
  for (int64_t i = 0; i < state.view.precision_count; ++i) {
    state.precisions.push_back(state.view.precisions[i]);
    words.push_back(optionsText([&](std::string *scratch, char *out, int64_t capacity) {
      return zpf_compress_precision_text(state.view.precisions[i], zpfTextLookup, scratch, out, capacity);
    }));
  }
  GtkWidget *precisionRow = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  state.precision = dropDownOf("advanced_precision", words);
  gtk_widget_set_hexpand(state.precision, TRUE);
  gtk_box_append(GTK_BOX(precisionRow),
                 captioned("advanced_precision_label", ZPF_TEXT("Timestamp precision:"), state.precision));
  gtk_box_append(GTK_BOX(precisionRow), state.precision);
  g_signal_connect(state.precision, "notify::selected",
                   G_CALLBACK(+[](GObject *down, GParamSpec *, gpointer at) {
                     zpfBarrier([&] {
                       auto &s = *static_cast<Advanced *>(at);
                       const guint index = gtk_drop_down_get_selected(GTK_DROP_DOWN(down));
                       if (!s.showing && index < s.precisions.size())
                         s.edit(ZPF_OPT_PRECISION, s.precisions[index]);
                     });
                   }),
                   &state);
  row(ZPF_OPT_PRECISION_SET, ZPF_OPT_PRECISION, "advanced_precision", precisionRow);
  const struct {
    int set, value;
    const char *id, *text;
  } stamps[] = {{ZPF_OPT_MTIME_SET, ZPF_OPT_MTIME, "advanced_mtime", ZPF_TEXT("Store modification time")},
                {ZPF_OPT_CTIME_SET, ZPF_OPT_CTIME, "advanced_ctime", ZPF_TEXT("Store creation time")},
                {ZPF_OPT_ATIME_SET, ZPF_OPT_ATIME, "advanced_atime", ZPF_TEXT("Store last access time")},
                {ZPF_OPT_LATEST_SET, ZPF_OPT_LATEST, "advanced_latest",
                 ZPF_TEXT("Set archive time to latest file time")}};
  for (const auto &stamp : stamps)
    row(stamp.set, stamp.value, stamp.id, check(stamp.value, stamp.id, stamp.text, nullptr));
  check(ZPF_OPT_PRESERVE_ATIME, "advanced_preserve_atime",
        ZPF_TEXT("Do not change source files last access time"), layout);
  state.show();
  GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_halign(buttons, GTK_ALIGN_END);
  GtkWidget *ok = gtk_button_new_with_label(zpfTr("OK").c_str());
  gtk_widget_set_name(ok, "ok");
  GtkWidget *cancel = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Cancel")).c_str());
  gtk_widget_set_name(cancel, "cancel");
  // Help: the Options' page (zpf_help_text), over the dialog.
  GtkWidget *help = gtk_button_new_with_label(zpfTr("Help").c_str());
  gtk_widget_set_name(help, "help");
  g_signal_connect(help, "clicked", G_CALLBACK(+[](GtkButton *, gpointer dialog) {
                     zpfBarrier([&] { zpfShowHelp(GTK_WINDOW(dialog), ZPF_HELP_ADD_OPTIONS); });
                   }),
                   dialog);
  for (GtkWidget *b : {ok, cancel, help})
    gtk_box_append(GTK_BOX(buttons), b);
  gtk_box_append(GTK_BOX(layout), buttons);
  gtk_window_set_child(GTK_WINDOW(dialog), layout);
  gtk_window_set_default_widget(GTK_WINDOW(dialog), ok);
  zpfEscapeCloses(GTK_WINDOW(dialog));
  ZpfGtkModal modal(0);
  modal.answers(ok, 1);
  modal.answers(cancel, 0);
  const bool accepted = modal.run(GTK_WINDOW(dialog), window()) == 1;
  gtk_window_destroy(GTK_WINDOW(dialog));
  g_object_unref(dialog);
  if (!accepted)
    return;
  if (zpf_compress_set_options(model_, &state.edited))
    throw std::runtime_error(zpfTr("Compression model unavailable"));
  showOptions();
}

// --------------------------------------------------------- the scratch store

namespace {
// The core's words for a scratch failure, or the result's own when it gave
// none (out of memory).
std::string scratchFailure(int64_t result, const char *message) {
  return *message ? std::string(message) : zpfEngineError(result);
}
// This process's session: opened on first use, and kept once it has
// opened; a failure is not kept, so the next use tries again. One that
// broke while 7zpfm runs (its folder removed by a cache cleaner) is
// replaced when it is given as broken, as Qt's. A failure's result goes to
// failed.
ZpfScratch *scratchSession(std::string &error, int64_t &failed, ZpfScratch *broken = nullptr,
                           bool *fresh = nullptr) {
  static std::mutex mutex;
  static ZpfScratch *open = nullptr;
  std::lock_guard<std::mutex> lock(mutex);
  if (fresh)
    *fresh = false;
  if (open && open != broken)
    return open;
  std::string root = zpfGtkScratchRoot(), scratch;
  const std::string base = root.substr(0, root.rfind('/')), leaf = root.substr(root.rfind('/') + 1);
  std::vector<char> message(65536, '\0');
  ZpfScratch *made = nullptr;
  const int64_t r = zpf_scratch_open(base.c_str(), leaf.c_str(), &made, zpfTextLookup, &scratch,
                                     message.data(), int64_t(message.size()));
  if (r != ZPFM_OK) {
    error = scratchFailure(r, message.data());
    failed = r;
    return nullptr;
  }
  // The broken session replaced stays open for its items, and reachable to
  // the end, as the open one: a hold, not a leak.
  if (open) {
    static auto *const replaced = new std::vector<ZpfScratch *>;
    replaced->push_back(open);
  }
  open = made;
  if (fresh)
    *fresh = true;
  return open;
}
} // namespace

ZpfGtkScratchItem::ZpfGtkScratchItem(int64_t category) {
  bool fresh = false;
  session = scratchSession(error, failed, nullptr, &fresh);
  while (session) {
    std::string scratch;
    std::vector<char> made(PATH_MAX + 1, '\0'), message(65536, '\0');
    const int64_t r = zpf_scratch_item(session, category, made.data(), int64_t(made.size()), zpfTextLookup,
                                       &scratch, message.data(), int64_t(message.size()));
    if (r == ZPFM_OK) {
      path = made.data();
      failed = ZPFM_OK;
      return;
    }
    error = scratchFailure(r, message.data());
    failed = r;
    // A kept session shown broken (its store or folder removed or replaced
    // while 7zpfm runs) is replaced once; any other failure keeps its reason.
    if (fresh || (r != ZPFM_ERR_NOT_FOUND && r != ZPFM_ERR_CHANGED))
      break;
    session = scratchSession(error, failed, session, &fresh);
  }
  // The session and the item's path are small bookkeeping: out of memory
  // making either ends 7zpfm (core/os/fatal_exit.hpp), for every caller, as
  // Qt's.
  if (failed == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
}

bool ZpfGtkScratchItem::remove() {
  if (path.empty())
    return true;
  std::string scratch;
  std::vector<char> message(65536, '\0');
  const int64_t r = zpf_scratch_discard(session, path.c_str(), zpfTextLookup, &scratch, message.data(),
                                        int64_t(message.size()));
  if (r != ZPFM_OK) {
    error = scratchFailure(r, message.data());
    failed = r;
    return false;
  }
  path.clear();
  return true;
}

std::string zpfGtkScratchRoot() {
  std::string cache = zpfEnvironmentBytes("XDG_CACHE_HOME");
  if (cache.empty() || cache[0] != '/') {
    const std::string home = zpfEnvironmentBytes("HOME");
    cache = (home.empty()         ? std::string()
             : home.back() == '/' ? home.substr(0, home.size() - 1)
                                  : home) +
            "/.cache";
  }
  return cache + "/7zpfm/scratch-v1";
}

std::string zpfProgramOutput(const ZpfProcess *process, int64_t *read) {
  char said[4097] = {};
  *read = zpf_process_output(process, said, sizeof said);
  return *read < 0 ? std::string() : std::string(said);
}

// ------------------------------------------------------------ the command

namespace {
int64_t compressionProgress(void *p, const ZpfArchiveProgress *snapshot) {
  auto &s = *static_cast<ZpfWorkerState *>(p);
  if (s.events)
    ZpfProgressEvents::observe(s.events, snapshot);
  return s.stopping() ? 1 : 0;
}

// The mail program started for an attachment (zpf_mail_start): xdg-email
// --attach, its start failing at once when it cannot be started, its error
// output kept.
struct MailStart {
  int64_t result = ZPFM_ERR_NOT_FOUND, errnum = 0;
  ZpfProcess *process = nullptr;
};
MailStart startMail(const std::string &attachment) {
  MailStart start;
  start.result = zpf_mail_start(attachment.c_str(), nullptr, &start.process, &start.errnum);
  return start;
}

// The mail program's end, waited for while the window answers.
struct MailWait {
  ZpfProcess *process;
  GMainLoop *loop;
  bool ended = false, late = false;
  int64_t status = 0;
};
gboolean mailLooked(gpointer at) {
  return zpfBarrier([&]() -> gboolean {
    auto &w = *static_cast<MailWait *>(at);
    int64_t status = 0;
    const int64_t r = zpf_process_wait(w.process, 0, &status);
    if (r == 0)
      return G_SOURCE_CONTINUE;
    w.ended = true;
    // An end that could not be read tells nothing: it was handed out.
    w.status = r < 0 ? 0 : status;
    g_main_loop_quit(w.loop);
    return G_SOURCE_REMOVE;
  });
}
gboolean mailReadable(gint, GIOCondition, gpointer at) {
  return zpfBarrier([&] { return mailLooked(at); });
}
gboolean mailLate(gpointer at) {
  return zpfBarrier([&]() -> gboolean {
    auto &w = *static_cast<MailWait *>(at);
    w.late = true;
    g_main_loop_quit(w.loop);
    return G_SOURCE_REMOVE;
  });
}
// A mail program ended for running out of time: its end collected when it
// comes, then its handle freed.
gboolean mailCollected(gpointer at) {
  return zpfBarrier([&]() -> gboolean {
    auto *process = static_cast<ZpfProcess *>(at);
    int64_t status = 0;
    if (zpf_process_wait(process, 0, &status) == 0)
      return G_SOURCE_CONTINUE;
    zpf_process_free(process);
    return G_SOURCE_REMOVE;
  });
}
gboolean mailCollectable(gint, GIOCondition, gpointer at) {
  return zpfBarrier([&] { return mailCollected(at); });
}
// The program started, waited for while the window answers for at most
// ZPF_MAIL_WAIT_MS (the seam's wait in a test), as Qt's zpfComposeMail: true
// once the mail program has the attachment (handedOut once it may read it),
// else why in error. One that runs out of time is ended without a wait for
// its end, which a program asleep where no signal reaches it would hold: a
// watch of its own collects it. The start's handle is freed, then or once
// that end is collected.
bool composeMail(const std::string &attachment, const MailStart &start, std::string &error, bool &handedOut) {
  handedOut = false;
  const auto failed = [&](int64_t result, int64_t status, const std::string &output) {
    error =
        zpfCoreText(zpf_mail_failure_text, result, start.errnum, status, output.c_str(), attachment.c_str());
    while (!error.empty() && (error.back() == '\n' || error.back() == ' '))
      error.pop_back();
    return false;
  };
  if (start.result != ZPFM_OK)
    return failed(start.result, 0, {});
  // From here the mail program may read the attachment.
  handedOut = true;
  MailWait wait{start.process, g_main_loop_new(nullptr, FALSE)};
  const int64_t fd = zpf_process_fd(start.process);
  const guint watch =
      fd >= 0 ? g_unix_fd_add(int(fd), G_IO_IN, mailReadable, &wait) : g_timeout_add(100, mailLooked, &wait);
  const guint timer = g_timeout_add(
      guint(zpfGtkSeams().mailWait ? zpfGtkSeams().mailWait() : ZPF_MAIL_WAIT_MS), mailLate, &wait);
  g_main_loop_run(wait.loop);
  g_main_loop_unref(wait.loop);
  if (!wait.ended)
    g_source_remove(watch);
  if (!wait.late)
    g_source_remove(timer);
  // What it wrote, or that it could not be read and why.
  int64_t read = 0;
  std::string said = zpfProgramOutput(start.process, &read);
  if (read < 0)
    said = zpfCoreText(zpf_process_unread_text, read);
  if (wait.ended) {
    zpf_process_free(start.process);
  } else {
    wait.status = ZPF_MAIL_TIMED_OUT;
    zpf_process_end(start.process);
    const int64_t ending = zpf_process_fd(start.process);
    if (ending >= 0)
      g_unix_fd_add(int(ending), G_IO_IN, mailCollectable, start.process);
    else
      g_timeout_add(100, mailCollected, start.process);
  }
  return wait.status == 0 || failed(ZPFM_OK, wait.status, said);
}

// The engine properties the choices give, kept for the run.
struct Properties {
  std::vector<std::string> names, texts;
  std::vector<int64_t> types, values;
  static int collect(void *user, const char *name, int64_t value, const char *text) {
    try {
      auto &p = *static_cast<Properties *>(user);
      p.names.emplace_back(name);
      p.texts.emplace_back(text ? text : "");
      p.types.push_back(text ? ZPF_ARCHIVE_PROP_TEXT : ZPF_ARCHIVE_PROP_UINT);
      p.values.push_back(value);
      return 0;
    } catch (...) {
      return 1;
    }
  }
};

// Add to "name.7z" and the like (the plan's ZPF_ADD_PLAN_DEFAULTS):
// upstream's defaults for the step's format, the archive asked about only
// when it exists (not for Compress and email), and the defaults' properties
// collected. False when nothing runs.
bool quickDefaults(GtkWindow *parent, const ZpfPlanStep &step, Properties &properties) {
  const std::string title = zpfTr("Add to Archive");
  // The model's failures are allocations: the fatal exit.
  zpf_compress *raw = nullptr;
  if (zpf_compress_open(ZPF_COMPRESS_ABI_VERSION, 0, -1, &raw))
    zpf::out_of_memory_exit();
  std::unique_ptr<zpf_compress, void (*)(zpf_compress *)> model(raw, zpf_compress_close);
  int64_t count = 0, selected = 0, enabled = 0;
  if (zpf_compress_set_single_file(raw, step.flags & ZPF_ADD_PLAN_SINGLE ? 1 : 0) ||
      zpf_compress_field(raw, ZPF_C_FORMAT, &count, &selected, &enabled))
    zpf::out_of_memory_exit();
  for (int64_t i = 0; i < count; ++i)
    if (!std::strcmp(step.text, zpf_compress_choice(raw, ZPF_C_FORMAT, i)) &&
        zpf_compress_select(raw, ZPF_C_FORMAT, i))
      zpf::out_of_memory_exit();
  if (!(step.flags & ZPF_ADD_PLAN_EMAIL)) {
    const ZpfCompressDraft draft{ZPF_COMPRESS_ABI_VERSION,
                                 sizeof(draft),
                                 step.path,
                                 step.name,
                                 nullptr,
                                 nullptr,
                                 0,
                                 0,
                                 nullptr,
                                 ZPF_ARCHIVE_MODE_ADD,
                                 0,
                                 ZPF_COMPRESS_QUICK};
    if (!passChecks(parent, raw, draft, true))
      return false;
  }
  std::string scratch;
  std::vector<char> diagnostic(65536, '\0');
  if (zpf_compress_properties_text(raw, 0, Properties::collect, &properties, diagnostic.data(),
                                   int64_t(diagnostic.size()), zpfTextLookup, &scratch)) {
    zpfBox(parent, title, diagnostic.data());
    return false;
  }
  return true;
}
} // namespace

namespace {
// Add's plan for input, symbol's, as Qt's zpfAddItems: its steps below, the
// run's items those chosen gives (named from the folder the step names;
// deleting: Delete files after compression is on), list at its listing.
void runAdd(const ZpfEngineLink *link, GtkWindow *parent, const char *symbol, const ZpfPlanInput &input,
            const std::function<std::vector<std::string>(const ZpfPlanStep &, bool deleting)> &chosen,
            const std::function<void()> &list) {
  const std::string title = zpfTr("Add to Archive");
  // The dialog's choices (or the defaults), kept for the run.
  int64_t updateMode = ZPF_ARCHIVE_MODE_ADD, storeLinks = 0;
  ZpfArchiveAdvanced advanced{1, sizeof(advanced), 0, 0, 0, 0, 0, 0, 0, 0, 0, nullptr, nullptr};
  std::string format, pass, volumeSizes;
  bool encrypt = false;
  Properties properties;
  // Compress and email's attachment folder, in the store's mail folder,
  // which the plan removes when the attachment never reaches the mail
  // program.
  std::unique_ptr<ZpfGtkScratchItem> mail;
  // The plan's hand-off before any file is deleted, started on the worker:
  // what the program does with it is waited for once the operation is done.
  struct MailHandoff {
    std::string output;
    bool asked = false;
    MailStart start;
  } handoff;
  const auto perform = [&](const ZpfPlanStep &step, std::string &given, bool &gave) -> int64_t {
    if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_ADD_PLAN_DELETING)) {
      // Tree view's question, asked only before Delete files after
      // compression; nothing is removed on Enter alone.
      if (!advanced.delete_sources)
        return ZPF_PLAN_YES;
      const int said = zpfAsk(parent, step.title, step.text, {zpfTr("&Yes"), zpfTr("&No"), zpfTr("&Cancel")},
                              2, 2, {}, nullptr, "hiddenItems");
      return said == 0 ? ZPF_PLAN_YES : said == 1 ? ZPF_PLAN_NO : ZPF_PLAN_CANCEL;
    }
    if (step.kind == ZPF_PLAN_QUESTION) {
      zpfBox(parent, step.title, step.text);
      return ZPF_PLAN_OK;
    }
    if (step.kind == ZPF_PLAN_DIALOG && step.what == ZPF_ADD_PLAN_DEFAULTS) {
      if (!quickDefaults(parent, step, properties))
        return ZPF_PLAN_CANCEL;
      format = step.text;
      return ZPF_PLAN_OK;
    }
    if (step.kind == ZPF_PLAN_DIALOG) {
      ZpfGtkCompress d(step.path, step.flags & ZPF_ADD_PLAN_SINGLE, step.name,
                       step.flags & ZPF_ADD_PLAN_EMAIL, link, parent);
      // OK has checked the fields and asked its questions (the core's order).
      if (!d.run())
        return ZPF_PLAN_CANCEL;
      int64_t failure = ZPFM_OK;
      const std::string output = d.archivePath(&failure);
      if (failure == ZPFM_ERR_NO_MEM) {
        zpfBox(parent, step.title, zpfEngineError(failure));
        return failure;
      }
      format = d.fieldChoice(ZPF_C_FORMAT);
      updateMode = d.updateMode();
      advanced = d.advanced(&storeLinks);
      const zpf_compress_info caps = d.info();
      // The sizes where the format offers volumes (not Compress and email),
      // trimmed; as upstream's dialog, '-' ends them: with none before it
      // ("-"), there are no volumes.
      if (caps.caps & ZPF_C_VOLUMES) {
        if (!d.volumes(volumeSizes)) {
          zpfBox(parent, step.title, zpfEngineError(ZPFM_ERR_TEXT_NUL));
          return ZPFM_ERR_INVALID_ARG;
        }
        const size_t first = volumeSizes.find_first_not_of(" \t\r\n\f\v");
        volumeSizes =
            first == std::string::npos
                ? std::string()
                : volumeSizes.substr(first, volumeSizes.find_last_not_of(" \t\r\n\f\v") - first + 1);
        const int64_t split = zpf_archive_volume_split(volumeSizes.c_str());
        if (split < 0) {
          zpfBox(parent, step.title, zpfEngineError(split));
          return split;
        }
        if (split == 0)
          volumeSizes.clear();
      }
      // A format that cannot encrypt keeps the typed password in its
      // disabled field, as upstream's; the run takes none for it.
      if (caps.caps & ZPF_C_ENCRYPT)
        d.password(pass);
      encrypt = !pass.empty();
      std::string scratch;
      std::vector<char> diagnostic(65536, '\0');
      if (zpf_compress_properties_text(d.model(), encrypt ? 1 : 0, Properties::collect, &properties,
                                       diagnostic.data(), int64_t(diagnostic.size()), zpfTextLookup,
                                       &scratch)) {
        zpfBox(parent, step.title, diagnostic.data());
        return ZPFM_ERR_INVALID_ARG;
      }
      if (output.empty()) {
        zpfBox(parent, step.title, checkText(nullptr, nullptr, ZPF_COMPRESS_CHECK_PATH, 1));
        return ZPFM_ERR_INVALID_ARG;
      }
      given = output;
      gave = true;
      return ZPF_PLAN_OK;
    }
    if (step.kind != ZPF_PLAN_RUN)
      return ZPFM_OK;
    if (step.what == ZPF_ADD_PLAN_ATTACH) {
      // Made as upstream makes it in a temporary folder; kept until the
      // plan removes it, where a failure can be told.
      mail = std::make_unique<ZpfGtkScratchItem>(ZPF_SCRATCH_MAIL);
      given = mail->path.empty() ? mail->error : mail->path;
      gave = true;
      return mail->path.empty() ? ZPFM_ERR_WRITE : ZPFM_OK;
    }
    if (step.what == ZPF_ADD_PLAN_MAIL) {
      // Started before the files were deleted (then watched whatever the
      // run returned), or now.
      if (!(step.flags & ZPF_ADD_PLAN_MADE) && !handoff.asked)
        return ZPFM_ERR_NOT_FOUND;
      std::string error;
      bool handedOut = false;
      if (!composeMail(step.path, handoff.asked ? handoff.start : startMail(step.path), error, handedOut)) {
        given = error;
        gave = true;
      }
      return handedOut ? ZPFM_OK : ZPFM_ERR_NOT_FOUND;
    }
    if (step.what == ZPF_ADD_PLAN_DISCARD) {
      if (mail && !mail->remove()) {
        given = mail->error;
        gave = true;
        return ZPFM_ERR_WRITE;
      }
      return ZPFM_OK;
    }
    const std::vector<std::string> items = chosen(step, advanced.delete_sources != 0);
    if (items.empty())
      return ZPFM_ERR_ABORTED;
    std::vector<const char *> inputs;
    for (const auto &name : items)
      inputs.push_back(name.c_str());
    std::vector<ZpfArchiveProperty> props;
    for (size_t i = 0; i < properties.names.size(); ++i)
      props.push_back({properties.names[i].c_str(), properties.types[i], properties.values[i],
                       properties.texts[i].c_str()});
    // An existing archive is updated, as upstream's Add.
    const ZpfArchiveOptions options{1,
                                    sizeof(options),
                                    format.c_str(),
                                    ZPF_ARCHIVE_EXISTING_UPDATE,
                                    encrypt ? pass.c_str() : nullptr,
                                    props.data(),
                                    int64_t(props.size())};
    const ZpfArchivePolicy policy{ZPF_ARCHIVE_POLICY_LINKS_VERSION, sizeof(policy), 0, storeLinks};
    // The archive goes to the mail program before any file is deleted; one
    // whose mail program cannot be started keeps every file.
    if (step.flags & ZPF_ADD_PLAN_MAIL_FIRST) {
      handoff.output = step.path;
      advanced.before_delete = [](void *user, const char *) -> int64_t {
        auto &h = *static_cast<MailHandoff *>(user);
        try {
          h.asked = true;
          h.start = startMail(h.output);
        } catch (const std::bad_alloc &) {
          h.start.result = ZPFM_ERR_NO_MEM;
        } catch (...) {
          h.start.result = ZPFM_ERR_INTERNAL;
        }
        return h.start.result == ZPFM_OK ? 0 : 1;
      };
      advanced.before_delete_user = &handoff;
    }
    ZpfWorkerState state;
    ZpfGtkProgress window(ZPF_OPERATION_COMPRESS, parent);
    return zpfRunOperation(window, state, [&](const ZpfmUpdateCallbacks *events) {
      return zpf_archive_run_advanced_progress(step.name, step.path, inputs.data(), int64_t(inputs.size()),
                                               &options, &policy, updateMode,
                                               volumeSizes.empty() ? nullptr : volumeSizes.c_str(), &advanced,
                                               events, &state, compressionProgress);
    });
  };
  // The plan's steps, as the core gives them (zpf_command_plan).
  std::string scratch;
  ZpfCommandPlan *plan = nullptr;
  ZpfPlanStep step{};
  int64_t r = zpf_command_plan(symbol, &input, zpfTextLookup, &scratch, &plan, &step);
  while (r == ZPFM_OK && step.kind != ZPF_PLAN_DONE) {
    int64_t result = ZPFM_OK;
    std::string given;
    bool gave = false;
    if (step.kind != ZPF_PLAN_LIST)
      result = perform(step, given, gave);
    else
      list();
    r = zpf_command_plan_next(plan, result, gave ? given.c_str() : nullptr, zpfTextLookup, &scratch, &step);
  }
  zpf_command_plan_free(plan);
  if (r != ZPFM_OK)
    zpfBox(parent, title, zpfEngineError(r));
}
} // namespace

void zpfAdd(const ZpfEngineLink *link, ZpfGtkPanel *panel, const char *symbol, GtkWindow *parent) {
  // The menu bar's and the toolbar's Add act on every item when none is
  // selected (upstream's Get_ItemIndices_OperSmart).
  const bool toolbar = !std::strcmp(symbol, "kMenuCmdID_Toolbar_Add");
  // Names that cannot be read start nothing, said.
  const std::string title = zpfTr("Add to Archive");
  std::vector<std::string> names;
  if (const int64_t read =
          panel->selectedNames(toolbar ? ZPFM_SEL_OPERATED_SMART : ZPFM_SEL_OPERATED, &names);
      read != ZPFM_OK) {
    zpfBox(parent, title, zpfEngineError(read));
    return;
  }
  if (names.empty())
    return;
  // The folder as the panel shows it, and the folder it shows: the
  // questions' nested loops can navigate the panel.
  const std::string folder = panel->path();
  ZpfmFolder *const shown = panel->folder();
  const auto retained = panel->identity();
  const ZpfPlanInput input{0, shown, nullptr, 0, folder.c_str(), nullptr, ZPFM_OK, nullptr, 0};
  // The panel is listed again, its marks and focus kept, unless it has
  // since shown another folder; a refresh that fails keeps the rows, said
  // stale.
  runAdd(
      link, parent, symbol, input,
      [&](const ZpfPlanStep &step, bool) {
        if (!(step.flags & ZPF_ADD_PLAN_SHOWN))
          return names;
        // The shown items alone: names that cannot be read add nothing, said.
        std::vector<std::string> shownNames;
        if (const int64_t read = panel->selectedNames(ZPF_SEL_OPERATED_SHOWN, &shownNames); read != ZPFM_OK)
          zpfBox(parent, title, zpfEngineError(read));
        return shownNames;
      },
      [&] {
        if (panel->folder() == shown && panel->identity() == retained) {
          std::string error;
          panel->refresh(&error);
        }
      });
}

void zpfAddDropped(const ZpfEngineLink *link, GtkWindow *parent, const std::vector<std::string> &paths,
                   const std::string &folder,
                   const std::function<bool(std::vector<std::string> *)> &deleteAfter, const char *symbol) {
  if (paths.empty())
    return;
  // The archive's folder: the drop's, else the first file's, but not the
  // temporary folder (zpf_transfer_drop_folder).
  const std::string temporary = zpfGtkScratchRoot();
  const auto placed = [&](char *out, int64_t capacity) {
    return zpf_transfer_drop_folder(folder.empty() ? nullptr : folder.c_str(), paths.front().c_str(),
                                    temporary.empty() ? nullptr : temporary.c_str(), out, capacity);
  };
  int64_t r = ZPFM_OK;
  const std::string at = zpfSizedString(placed, &r);
  if (r != ZPFM_OK || at.empty()) {
    zpfBox(parent, zpfTr("Add to Archive"), zpfEngineError(r != ZPFM_OK ? r : ZPFM_ERR_INTERNAL));
    return;
  }
  std::vector<const char *> list;
  for (const auto &path : paths)
    list.push_back(path.c_str());
  const ZpfPlanInput input{
      0, nullptr, nullptr, 0, at.c_str(), nullptr, ZPFM_OK, list.data(), int64_t(list.size())};
  runAdd(
      link, parent, symbol, input,
      [&](const ZpfPlanStep &step, bool deleting) {
        // The paths, or with Delete files after compression those the
        // drop's own question leaves, below the folder the plan names them
        // from.
        std::vector<std::string> picked = paths, names;
        if (deleting && deleteAfter && !deleteAfter(&picked))
          return names;
        const std::string source = step.name;
        for (const auto &path : picked)
          names.push_back(path.substr(source == "/" ? 1 : std::min(path.size(), source.size() + 1)));
        return names;
      },
      [] {});
}
