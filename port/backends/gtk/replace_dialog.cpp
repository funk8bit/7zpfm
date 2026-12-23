#include "replace_dialog.h"

#include "../../abi/options/zpfm_options.h"
#include "../../abi/text/zpfm_text.h"
#include "localisation.h"
#include "menu_bar.h"
#include "progress_window.h"

#include <new>
#include <string>

namespace {
// The fixed words the core gives (zpf_replace_title, _label, _button); the
// rows of the files are shown as they are.
[[maybe_unused]] const char *const replaceSources[] = {
    ZPF_TEXT("Confirm File Replace"),
    ZPF_TEXT("Destination folder already contains processed file."),
    ZPF_TEXT("Would you like to replace the existing file"),
    ZPF_TEXT("with this one?"),
    ZPF_TEXT("&Yes"),
    ZPF_TEXT("Yes to &All"),
    ZPF_TEXT("A&uto Rename"),
    ZPF_TEXT("&No"),
    ZPF_TEXT("No to A&ll"),
    ZPF_TEXT("&Cancel"),
};
} // namespace

ZpfGtkReplace::ZpfGtkReplace(bool extras, bool no, GtkWindow *parent) : parent_(parent) {
  if (zpf_replace_open(ZPF_REPLACE_ABI_VERSION, extras, no, &model_))
    throw std::bad_alloc();
  window_ = GTK_WIDGET(g_object_ref_sink(gtk_window_new()));
  gtk_widget_set_name(window_, "replaceQuestion");
  zpfSetWindowTitle(GTK_WINDOW(window_), zpfTr(zpf_replace_title()));
  gtk_window_set_default_size(GTK_WINDOW(window_), 540, 350);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  const auto prompt = [&](int i) {
    GtkWidget *line = gtk_label_new(zpfTr(zpf_replace_label(i)).c_str());
    gtk_widget_set_name(line, ("prompt" + std::to_string(i)).c_str());
    gtk_label_set_xalign(GTK_LABEL(line), 0);
    gtk_box_append(GTK_BOX(content), line);
  };
  prompt(0);
  prompt(1);
  for (int i = 0; i < 2; ++i) {
    if (i)
      prompt(2);
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_margin_bottom(row, 12);
    // The system's icon for a file, as Qt's style's file icon.
    GtkWidget *icon = gtk_image_new_from_icon_name("text-x-generic");
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 32);
    gtk_widget_set_name(icon, ("icon" + std::to_string(i)).c_str());
    gtk_widget_set_valign(icon, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(row), icon);
    // The paths come from the archive or the disk: plain text.
    files_[i] = gtk_label_new("");
    gtk_widget_set_name(files_[i], i ? "incoming" : "existing");
    gtk_label_set_xalign(GTK_LABEL(files_[i]), 0);
    gtk_label_set_selectable(GTK_LABEL(files_[i]), TRUE);
    gtk_widget_set_hexpand(files_[i], TRUE);
    gtk_box_append(GTK_BOX(row), files_[i]);
    gtk_box_append(GTK_BOX(content), row);
  }
  GtkWidget *grid = gtk_grid_new();
  gtk_widget_set_name(grid, "actions");
  gtk_widget_set_halign(grid, GTK_ALIGN_END);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 6);
  gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
  zpf_replace_info info{};
  zpf_replace_info_get(model_, &info);
  for (int i = 0; i < ZPF_R_ACTION_COUNT; ++i) {
    GtkWidget *actionButton = buttons_[i] =
        gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr(zpf_replace_button(i))).c_str());
    gtk_widget_set_name(actionButton, ("action" + std::to_string(i)).c_str());
    g_object_set_data(G_OBJECT(actionButton), "zpf-action", GINT_TO_POINTER(i));
    gtk_grid_attach(GTK_GRID(grid), actionButton, i % 3, i / 3, 1, 1);
    gtk_widget_set_visible(actionButton,
                           extras || (i != ZPF_R_YES_ALL && i != ZPF_R_NO_ALL && i != ZPF_R_AUTO_RENAME));
    gtk_widget_set_sensitive(actionButton, FALSE);
    g_signal_connect(actionButton, "clicked", G_CALLBACK(pressedAction), this);
  }
  gtk_box_append(GTK_BOX(content), grid);
  gtk_window_set_child(GTK_WINDOW(window_), content);
  gtk_window_set_default_widget(GTK_WINDOW(window_), buttons_[info.default_action]);
  zpfEscapeCloses(GTK_WINDOW(window_));
  g_signal_connect(window_, "close-request", G_CALLBACK(+[](GtkWindow *, gpointer self) -> gboolean {
                     return zpfBarrier([&]() -> gboolean {
                       static_cast<ZpfGtkReplace *>(self)->reject();
                       return TRUE;
                     });
                   }),
                   this);
}

ZpfGtkReplace::~ZpfGtkReplace() {
  gtk_window_destroy(GTK_WINDOW(window_));
  g_object_unref(window_);
  zpf_replace_close(model_);
}

void ZpfGtkReplace::pressedAction(GtkButton *pressed, gpointer self) {
  zpfBarrier([&] {
    static_cast<ZpfGtkReplace *>(self)->choose(
        GPOINTER_TO_INT(g_object_get_data(G_OBJECT(pressed), "zpf-action")));
  });
}

int ZpfGtkReplace::begin(const zpf_replace_file &a, const zpf_replace_file &b) {
  int64_t result;
  std::string scratch;
  const int error = zpf_replace_begin_text(model_, &a, &b, &result, zpfTextLookup, &scratch);
  if (error)
    return error;
  for (int i = 0; i < 2; ++i)
    gtk_label_set_text(GTK_LABEL(files_[i]), zpf_replace_file_text(model_, i));
  for (GtkWidget *actionButton : buttons_)
    gtk_widget_set_sensitive(actionButton, result == ZPF_R_ASK);
  zpf_replace_info info{};
  zpf_replace_info_get(model_, &info);
  gtk_widget_grab_focus(buttons_[info.default_action]);
  return int(result);
}

int64_t ZpfGtkReplace::decision() const {
  int64_t d = ZPF_R_ABORT;
  zpf_replace_decision(model_, &d);
  return d;
}

int64_t ZpfGtkReplace::run() {
  ZpfGtkModal modal(0);
  modal.instead = [this] {
    reject();
  };
  modal_ = &modal;
  if (decision() == ZPF_R_ASK)
    modal.run(window(), parent_);
  modal_ = nullptr;
  return decision();
}

int64_t ZpfGtkReplace::askFromWorker(const ZpfReplaceQuestion &q) {
  int64_t answer = ZPF_R_ABORT;
  zpfOnMain([&] {
    // Each time as the core words it (zpf_replace_time), in UTC when
    // View > Time > UTC is on, as the panels read it (zpf_panel_options)
    // from the store the password question reads; a preference that cannot
    // be read is the panels' to say, its default shown here.
    ZpfPanelOptions shown{};
    const char *failed = nullptr;
    zpf_panel_options(zpfPasswordSettings().get, &shown, &failed);
    const auto when = [&](int64_t seconds) {
      return q.timesKnown ? zpfSizedString([&](char *out, int64_t capacity) {
        return zpf_replace_time(seconds, shown.time_utc, out, capacity);
      })
                          : std::string();
    };
    const std::string existingTime = when(q.existingTime), incomingTime = when(q.incomingTime);
    const zpf_replace_file existing{q.existing, q.existingSize,
                                    existingTime.empty() ? nullptr : existingTime.c_str()};
    const zpf_replace_file incoming{q.incoming, q.incomingSize,
                                    incomingTime.empty() ? nullptr : incomingTime.c_str()};
    // A question the model could not word (out of memory) is the
    // operation's failure, not a Cancel.
    const int asked = begin(existing, incoming);
    answer = asked < 0 ? asked : run();
  });
  return answer;
}

void ZpfGtkReplace::choose(int action) {
  int64_t d;
  if (zpf_replace_choose(model_, action, &d))
    return;
  for (GtkWidget *actionButton : buttons_)
    gtk_widget_set_sensitive(actionButton, FALSE);
  gtk_widget_set_visible(window_, FALSE);
  if (modal_)
    modal_->finishWith(int(d));
}

void ZpfGtkReplace::reject() {
  if (decision() == ZPF_R_ASK)
    choose(ZPF_R_CANCEL);
  // An uninitialised window closes too (there is no clash pending).
  gtk_widget_set_visible(window_, FALSE);
  if (modal_)
    modal_->finishWith(int(decision()));
}
