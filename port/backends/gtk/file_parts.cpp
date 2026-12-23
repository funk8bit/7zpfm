// Split File and Combine Files, as Qt's file_parts.cpp.
#include "operations.h"

#include "../../abi/parts/zpfm_file_parts.h"
#include "localisation.h"
#include "menu_bar.h"
#include "message.h"
#include "panel.h"
#include "progress_window.h"

#include <memory>

namespace {
// A field's whole text, a NUL too, as its buffer holds it; whether it holds
// none.
bool fieldText(GtkWidget *entry, std::string &out) {
  GtkEntryBuffer *buffer = gtk_entry_get_buffer(GTK_ENTRY(entry));
  out.assign(gtk_entry_buffer_get_text(buffer), gtk_entry_buffer_get_bytes(buffer));
  return out.find('\0') == std::string::npos;
}

GtkWidget *entryOf(const char *name, const std::string &text) {
  GtkWidget *entry = gtk_entry_new();
  gtk_widget_set_name(entry, name);
  gtk_widget_set_hexpand(entry, TRUE);
  // A path or a size reads left to right whatever the language.
  gtk_widget_set_direction(entry, GTK_TEXT_DIR_LTR);
  gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
  gtk_editable_set_text(GTK_EDITABLE(entry), text.c_str());
  return entry;
}

// Upstream's Split and Combine dialogs (SplitDialog.rc, the Combine
// information), made at the plan's first dialog step and open across the
// steps that read it or say something over it: OK ends a wait with the
// dialog still open; Cancel, Escape and the close button close it.
class PartsDialog {
public:
  PartsDialog(const ZpfPlanStep &step, bool split) {
    window_ = GTK_WIDGET(g_object_ref_sink(gtk_window_new()));
    gtk_widget_set_name(window_, "partsDialog");
    zpfSetWindowTitle(window(), step.title);
    gtk_window_set_default_size(window(), 480, -1);
    GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
    const auto caption = [&](const char *text) {
      GtkWidget *label = gtk_label_new(zpfTr(text).c_str());
      gtk_label_set_xalign(GTK_LABEL(label), 0);
      gtk_box_append(GTK_BOX(content), label);
    };
    caption(split ? ZPF_TEXT("Split to:") : ZPF_TEXT("Combine to:"));
    // A text, no list, as upstream's.
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    path_ = entryOf("path", step.path);
    GtkWidget *browse = gtk_button_new_with_label(zpfTr("...").c_str());
    gtk_widget_set_name(browse, "browse");
    g_signal_connect(browse, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                       zpfBarrier([&] {
                         auto &d = *static_cast<PartsDialog *>(self);
                         zpfChooseFolder(d.window(), d.path_, &d.browsing_);
                       });
                     }),
                     this);
    gtk_box_append(GTK_BOX(row), path_);
    gtk_box_append(GTK_BOX(row), browse);
    gtk_box_append(GTK_BOX(content), row);
    if (split) {
      // The volume sizes upstream offers (zpf_volume_size_choice), the
      // first proposed, in an entry with their list, as upstream's
      // CBS_DROPDOWN combo as GTK 4 can have one (G-01).
      caption(ZPF_TEXT("Split to volumes,  bytes:"));
      choices_ = gtk_string_list_new(nullptr);
      for (int64_t i = 0;; ++i) {
        const std::string choice = zpfSizedString(
            [i](char *out, int64_t capacity) { return zpf_volume_size_choice(i, out, capacity); });
        if (choice.empty())
          break;
        gtk_string_list_append(choices_, choice.c_str());
      }
      sizes_ = entryOf("sizes", g_list_model_get_n_items(G_LIST_MODEL(choices_))
                                    ? gtk_string_list_get_string(choices_, 0)
                                    : "");
      GtkListItemFactory *rows = gtk_signal_list_item_factory_new();
      g_signal_connect(rows, "setup", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *item, gpointer) {
                         zpfBarrier([&] {
                           GtkWidget *label = gtk_label_new(nullptr);
                           gtk_label_set_xalign(GTK_LABEL(label), 0);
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
      GtkWidget *list = gtk_list_view_new(
          GTK_SELECTION_MODEL(gtk_no_selection_new(G_LIST_MODEL(g_object_ref(choices_)))), rows);
      gtk_widget_set_name(list, "sizesRows");
      gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(list), TRUE);
      // A pick puts its text in the entry.
      g_signal_connect(list, "activate", G_CALLBACK(+[](GtkListView *, guint position, gpointer self) {
                         zpfBarrier([&] {
                           auto &d = *static_cast<PartsDialog *>(self);
                           if (position < g_list_model_get_n_items(G_LIST_MODEL(d.choices_)))
                             gtk_editable_set_text(GTK_EDITABLE(d.sizes_),
                                                   gtk_string_list_get_string(d.choices_, position));
                           gtk_menu_button_popdown(GTK_MENU_BUTTON(d.sizesList_));
                         });
                       }),
                       this);
      sizesList_ = gtk_menu_button_new();
      gtk_widget_set_name(sizesList_, "sizesList");
      gtk_widget_set_focusable(sizesList_, FALSE);
      GtkWidget *popover = gtk_popover_new();
      gtk_popover_set_child(GTK_POPOVER(popover), list);
      gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
      gtk_menu_button_set_popover(GTK_MENU_BUTTON(sizesList_), popover);
      GtkWidget *combo = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
      gtk_widget_add_css_class(combo, "linked");
      gtk_box_append(GTK_BOX(combo), sizes_);
      gtk_box_append(GTK_BOX(combo), sizesList_);
      gtk_box_append(GTK_BOX(content), combo);
    } else {
      // Upstream's information: the parts found and their folder; names on
      // disk, never markup.
      GtkWidget *info = gtk_label_new(step.text);
      gtk_widget_set_name(info, "partsInfo");
      gtk_label_set_xalign(GTK_LABEL(info), 0);
      gtk_label_set_selectable(GTK_LABEL(info), TRUE);
      gtk_box_append(GTK_BOX(content), info);
    }
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    gtk_widget_set_margin_top(buttons, 6);
    okButton_ = gtk_button_new_with_label(zpfTr("OK").c_str());
    gtk_widget_set_name(okButton_, "ok");
    cancelButton_ = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Cancel")).c_str());
    gtk_widget_set_name(cancelButton_, "cancel");
    gtk_box_append(GTK_BOX(buttons), okButton_);
    gtk_box_append(GTK_BOX(buttons), cancelButton_);
    gtk_box_append(GTK_BOX(content), buttons);
    gtk_window_set_child(window(), content);
    gtk_window_set_default_widget(window(), okButton_);
    zpfEscapeCloses(window());
  }
  ~PartsDialog() {
    if (browsing_) {
      g_cancellable_cancel(browsing_);
      g_object_unref(browsing_);
    }
    if (choices_)
      g_object_unref(choices_);
    gtk_window_destroy(window());
    g_object_unref(window_);
  }
  PartsDialog(const PartsDialog &) = delete;
  PartsDialog &operator=(const PartsDialog &) = delete;
  GtkWindow *window() const { return GTK_WINDOW(window_); }
  // Shows the dialog until OK is pressed (true), the dialog still open, or
  // it is closed.
  bool untilOk(GtkWindow *parent) {
    ZpfGtkModal modal(0);
    modal.keepShown = true;
    modal.answers(okButton_, 1);
    modal.answers(cancelButton_, 0);
    const bool pressed = modal.run(window(), parent) == 1;
    // The buttons answer the next wait's modal.
    for (GtkWidget *button : {okButton_, cancelButton_})
      g_signal_handlers_disconnect_matched(button, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, &modal);
    if (!pressed)
      hide();
    return pressed;
  }
  void hide() { gtk_widget_set_visible(window_, FALSE); }
  GtkWidget *path() const { return path_; }
  // Split's volume sizes, NULL for Combine.
  GtkWidget *sizes() const { return sizes_; }

private:
  GtkWidget *window_ = nullptr, *path_ = nullptr, *sizes_ = nullptr, *sizesList_ = nullptr,
            *okButton_ = nullptr, *cancelButton_ = nullptr;
  GtkStringList *choices_ = nullptr;
  GCancellable *browsing_ = nullptr;
};
} // namespace

void zpfFileParts(ZpfGtkPanel *panel, ZpfGtkPanel *other, bool split, GtkWindow *parent) {
  const std::string folder = panel->path(), app = zpfFrontendText(ZPF_FRONTEND_TEXT_APP_TITLE);
  // Names that cannot be read start nothing, said; any other selection is
  // the plan's.
  std::vector<std::string> names;
  if (const int64_t read = panel->selectedNames(ZPFM_SEL_OPERATED, &names); read != ZPFM_OK) {
    zpfBox(parent, app, zpfEngineError(read));
    return;
  }
  std::unique_ptr<PartsDialog> dialog;
  // The volume sizes as typed at OK, which the plan reads after the folder.
  std::string typedSizes;
  const ZpfPlanInput input{
      0, panel->folder(), other ? other->folder() : nullptr, 0, folder.c_str(), nullptr, ZPFM_OK, nullptr, 0};
  zpfFollowPlan(
      parent, app, split ? "IDM_SPLIT" : "IDM_COMBINE", input,
      [&](const ZpfPlanStep &step, std::string &given, bool &gave) -> int64_t {
        const bool over = step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_PARTS_PLAN_OVER);
        // The dialog closes before any step but its own and a box over it.
        if (dialog && step.kind != ZPF_PLAN_DIALOG && !over)
          dialog->hide();
        if (step.kind == ZPF_PLAN_QUESTION) {
          if (step.what == ZPF_PLAN_ASK_YES_NO_CANCEL) {
            const int answer =
                zpfAsk(parent, step.title, step.text, {zpfTr("&Yes"), zpfTr("&No"), zpfTr("&Cancel")}, 0, 2);
            return answer == 0 ? ZPF_PLAN_YES : answer == 1 ? ZPF_PLAN_NO : ZPF_PLAN_CANCEL;
          }
          zpfBox(over && dialog ? dialog->window() : parent, step.title, step.text);
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_DIALOG && step.what == ZPF_PARTS_PLAN_SIZES) {
          given = typedSizes;
          gave = true;
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_DIALOG) {
          if (!dialog)
            dialog.reset(new PartsDialog(step, split));
          for (;;) {
            if (!dialog->untilOk(parent))
              return ZPF_PLAN_CANCEL;
            // A field holding a NUL, which the core cannot take, is refused
            // over the dialog, which stays open.
            if (fieldText(dialog->path(), given) &&
                (!dialog->sizes() || fieldText(dialog->sizes(), typedSizes))) {
              gave = true;
              return ZPF_PLAN_OK;
            }
            zpfBox(dialog->window(), app, zpfTr("The text contains a NUL character."));
          }
        }
        // As upstream's (PanelSplitFile.cpp): no compressed size or ratio
        // (zpf_operation_title_text), each volume or part as the item, and a
        // split's title names the file.
        const std::string source = step.name, destination = step.path, volumes = step.text,
                          titled = step.title;
        const bool splitting = step.flags & ZPF_PARTS_PLAN_SPLIT;
        int64_t count = 0, total = 0;
        ZpfGtkProgress window(splitting ? ZPF_OPERATION_SPLIT : ZPF_OPERATION_COMBINE, parent);
        if (!titled.empty())
          window.events().take(ZPFM_UPDATE_ARCHIVE, titled.c_str(), ZPFM_OK);
        ZpfWorkerState state;
        return zpfRunOperation(window, state, [&](const ZpfmUpdateCallbacks *events) {
          return zpf_file_parts_run(source.c_str(), splitting ? volumes.c_str() : nullptr,
                                    destination.c_str(), events, &count, &total);
        });
      },
      // The acting panel is listed again, its marks and focus kept.
      [&](const ZpfPlanStep &) {
        std::string error;
        if (panel->path() == folder && !panel->refresh(&error) && !error.empty())
          zpfBox(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED), error);
      });
}
