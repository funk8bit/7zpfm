// Options, as Qt's options_dialog.cpp and its desktop_integration.cpp's
// association and service menu calls: upstream's OptionsDialog and its pages.
#include "options_dialog.h"

#include "../../abi/commands/zpfm_command_gate.h"
#include "../../abi/launch/zpfm_external.h"
#include "../../abi/linux/zpfm_linux_desktop.h"
#include "../../abi/text/zpfm_language.h"
#include "desktop_integration.h"
#include "localisation.h"
#include "menu_bar.h"
#include "message.h"
#include "os_names.h"
#include "progress_window.h"
#include "seams.h"

#include <algorithm>
#include <cstring>
#include <new>
#include <utility>

namespace {
// fn runs on instance's signal, through the barrier, while the instance
// lives. The data comes first (swapped), so one function takes any signal.
void onSignal(gpointer instance, const char *signal, std::function<void()> fn) {
  g_signal_connect_data(instance, signal, G_CALLBACK(+[](gpointer data) {
                          zpfBarrier([&] { (*static_cast<std::function<void()> *>(data))(); });
                        }),
                        new std::function<void()>(std::move(fn)),
                        GClosureNotify(+[](gpointer data, GClosure *) {
                          zpfBarrier([&] { delete static_cast<std::function<void()> *>(data); });
                        }),
                        G_CONNECT_SWAPPED);
}

GtkWidget *wrappedLabel(const std::string &text) {
  GtkWidget *shown = gtk_label_new(text.c_str());
  gtk_label_set_xalign(GTK_LABEL(shown), 0);
  gtk_label_set_wrap(GTK_LABEL(shown), TRUE);
  return shown;
}

GtkWidget *addCheck(GtkWidget *page, const char *name, const std::string &text, bool on) {
  GtkWidget *box = gtk_check_button_new_with_label(text.c_str());
  gtk_widget_set_name(box, name);
  gtk_check_button_set_active(GTK_CHECK_BUTTON(box), on);
  gtk_box_append(GTK_BOX(page), box);
  return box;
}

bool isOn(GtkWidget *box) {
  return gtk_check_button_get_active(GTK_CHECK_BUTTON(box)) != 0;
}

std::string entryText(GtkWidget *field) {
  return gtk_editable_get_text(GTK_EDITABLE(field));
}

// A field and its "..." in a row.
GtkWidget *addFieldRow(GtkWidget *page, GtkWidget *field, GtkWidget *browse) {
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_hexpand(field, TRUE);
  gtk_box_append(GTK_BOX(row), field);
  gtk_box_append(GTK_BOX(row), browse);
  gtk_box_append(GTK_BOX(page), row);
  return row;
}

const char *nonNull(const char *text) {
  return text ? text : "";
}

// The System page's column of a cell's widget, and the widget's cell.
struct Column {
  ZpfGtkOptions *self;
  int column;
  static void drop(gpointer data, GClosure *) {
    zpfBarrier([&] { delete static_cast<Column *>(data); });
  }
};
guint cellPosition(GtkWidget *child) {
  auto *cell = static_cast<GtkColumnViewCell *>(g_object_get_data(G_OBJECT(child), "zpf-cell"));
  return cell ? gtk_column_view_cell_get_position(cell) : GTK_INVALID_LIST_POSITION;
}
} // namespace

// A value as the page shows it: the one saved, or the core's default
// (zpf_option) with upstream's load rules; one that cannot be read disables
// editing, in the core's words.
ZpfGtkOptions::Value ZpfGtkOptions::read(const char *key, int64_t type) {
  ZpfmSetting value{};
  std::string buffer;
  const int64_t rc = zpf_read_text(buffer, &value, ZPF_CALL(link_, settings_get), key, type);
  Value out;
  if (type == ZPFM_SETTING_STRING) {
    if (rc == ZPFM_OK)
      out.text = nonNull(value.text);
    else if (rc != ZPFM_ERR_NOT_FOUND)
      fail(ZPF_SETTINGS_FAILED_READ, key, rc);
    return out;
  }
  if (zpf_option_number(key, rc, value.number, 0, &out.number) != ZPFM_OK)
    fail(ZPF_SETTINGS_FAILED_READ, key, rc);
  return out;
}

void ZpfGtkOptions::fail(int64_t failure, const char *key, int64_t result) {
  if (failure == ZPF_SETTINGS_FAILED_READ)
    readError_ = true;
  gtk_label_set_text(GTK_LABEL(error_),
                     zpfCoreText(zpf_settings_failure_text, failure, nonNull(key), result).c_str());
}

// An edit dirties the page, even when it is reverted.
void ZpfGtkOptions::draft(const std::string &key, const Draft &value) {
  pending_[key] = value;
  dirty();
}

void ZpfGtkOptions::dirty() {
  gtk_widget_set_sensitive(apply_, !readError_);
}

bool ZpfGtkOptions::apply() {
  if (readError_)
    return false;
  // A limit typed that the core does not take is refused before anything is
  // saved, as upstream's Settings page refuses it (E_INVALIDARG).
  for (const auto &item : pending_)
    if (!item.second.valid) {
      gtk_label_set_text(GTK_LABEL(error_), zpfEngineError(ZPFM_ERR_INVALID_ARG).c_str());
      return false;
    }
  // The pages' changes in one commit (zpf_settings_commit): in key order,
  // stopping at the first failure.
  std::vector<std::string> keys;
  std::vector<ZpfSettingDraft> items;
  for (const auto &item : pending_)
    keys.push_back(item.first);
  for (size_t i = 0; i < keys.size(); ++i) {
    const Draft &value = pending_[keys[i]];
    items.push_back(
        {keys[i].c_str(), value.type, value.number, value.text.c_str(), int64_t(value.text.size())});
  }
  std::vector<int64_t> done(items.size(), 0);
  int64_t failed = -1, failure = 0;
  const ZpfSettingSet set = [](void *link, const char *key, int64_t type,
                               const ZpfmSetting *value) -> int64_t {
    return ZPF_CALL(static_cast<const ZpfEngineLink *>(link), settings_set)(key, type, value);
  };
  const int64_t rc = zpf_settings_commit(items.data(), int64_t(items.size()), set,
                                         const_cast<ZpfEngineLink *>(link_), done.data(), &failed, &failure);
  bool saved = false;
  for (size_t i = 0; i < keys.size(); ++i)
    if (done[i]) {
      pending_.erase(keys[i]);
      saved = true;
    }
  if (saved && applied)
    applied();
  if (rc != ZPFM_OK) {
    fail(failure, failed >= 0 && size_t(failed) < keys.size() ? keys[size_t(failed)].c_str() : "", rc);
    return false;
  }
  // Then what the pages do beyond their values: the associations and the
  // shell menu; the first failure is said and the window stays open.
  status_.clear();
  for (const auto &run : appliers_) {
    const std::string error = run();
    if (!error.empty()) {
      gtk_label_set_text(GTK_LABEL(error_), error.c_str());
      return false;
    }
  }
  gtk_label_set_text(GTK_LABEL(error_), status_.c_str());
  gtk_widget_set_sensitive(apply_, FALSE);
  return true;
}

ZpfGtkOptions::ZpfGtkOptions(const ZpfEngineLink *link, GtkWindow *parent) : link_(link), parent_(parent) {
  window_ = GTK_WIDGET(g_object_ref_sink(gtk_window_new()));
  gtk_widget_set_name(window_, "optionsDialog");
  zpfSetWindowTitle(window(), zpfTr("Options"));
  gtk_window_set_default_size(window(), 540, 600);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  notebook_ = gtk_notebook_new();
  gtk_widget_set_name(notebook_, "OptionsTabs");
  gtk_widget_set_vexpand(notebook_, TRUE);
  gtk_box_append(GTK_BOX(content), notebook_);
  error_ = wrappedLabel("");
  gtk_widget_set_name(error_, "OptionsError");
  gtk_box_append(GTK_BOX(content), error_);
  // upstream's property sheet: OK, Cancel, Apply and Help.
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_halign(row, GTK_ALIGN_END);
  ok_ = gtk_button_new_with_label(zpfTr("OK").c_str());
  gtk_widget_set_name(ok_, "ok");
  GtkWidget *cancel = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Cancel")).c_str());
  gtk_widget_set_name(cancel, "cancel");
  apply_ = gtk_button_new_with_label(zpfTr("Apply").c_str());
  gtk_widget_set_name(apply_, "apply");
  gtk_widget_set_sensitive(apply_, FALSE);
  GtkWidget *help = gtk_button_new_with_label(zpfTr("Help").c_str());
  gtk_widget_set_name(help, "help");
  for (GtkWidget *button : {ok_, cancel, apply_, help})
    gtk_box_append(GTK_BOX(row), button);
  gtk_box_append(GTK_BOX(content), row);
  onSignal(ok_, "clicked", [this] {
    if (apply() && modal_)
      modal_->finishWith(1);
  });
  onSignal(cancel, "clicked", [this] {
    if (modal_)
      modal_->finishWith(0);
  });
  onSignal(apply_, "clicked", [this] { apply(); });
  // Help: the Options' page (zpf_help_text), over the window.
  onSignal(help, "clicked", [this] { zpfShowHelp(window(), ZPF_HELP_OPTIONS); });
  gtk_window_set_child(window(), content);
  gtk_window_set_default_widget(window(), ok_);
  zpfEscapeCloses(window());
  if (!link || !ZPF_HAS(link, settings_get) || !ZPF_HAS(link, settings_set)) {
    readError_ = true;
    gtk_label_set_text(GTK_LABEL(error_), zpfTr("Settings capability unavailable.").c_str());
    gtk_widget_set_sensitive(ok_, FALSE);
    return;
  }
  // The pages in upstream's order, each with its controls
  // (zpf_options_layout_row).
  std::vector<std::pair<ZpfOptionsRow, std::vector<ZpfOptionsRow>>> pages;
  for (int64_t i = 0; i < zpf_options_layout_count(); ++i) {
    ZpfOptionsRow layout{};
    if (zpf_options_layout_row(i, &layout) != ZPFM_OK)
      continue;
    if (!std::strcmp(layout.kind, "page"))
      pages.push_back({layout, {}});
    else if (!pages.empty())
      pages.back().second.push_back(layout);
  }
  for (const auto &[page, rows] : pages) {
    GtkWidget *box = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook_), box, gtk_label_new(zpfTr(page.label).c_str()));
    const std::string id = page.id;
    if (id == "IDD_SYSTEM")
      buildSystemPage(box);
    else if (id == "IDD_MENU")
      buildMenuPage(box, rows);
    else if (id == "IDD_FOLDERS")
      buildFoldersPage(box, rows);
    else if (id == "IDD_EDIT")
      buildEditorPage(box, rows);
    else if (id == "IDD_SETTINGS")
      buildSettingsPage(box, rows);
    else if (id == "IDD_LANG")
      buildLanguagePage(box, rows);
  }
  // The Language page's catalogue errors, in upstream's "Error in Lang
  // file", once it is first shown.
  g_signal_connect(notebook_, "switch-page",
                   G_CALLBACK(+[](GtkNotebook *, GtkWidget *shown, guint, gpointer data) {
                     zpfBarrier([&] {
                       auto &self = *static_cast<ZpfGtkOptions *>(data);
                       if (shown != self.languagePage_ || self.languageError_.empty())
                         return;
                       const std::string title = self.languageTitle_, error = self.languageError_;
                       self.languageError_.clear();
                       zpfBox(self.window(), title, error);
                     });
                   }),
                   this);
  if (readError_) {
    gtk_widget_set_sensitive(notebook_, FALSE);
    gtk_widget_set_sensitive(ok_, FALSE);
  }
}

ZpfGtkOptions::~ZpfGtkOptions() {
  if (browsing_) {
    g_cancellable_cancel(browsing_);
    g_object_unref(browsing_);
  }
  // The System page's cells unbind now, while the dialog their handlers
  // reach lives: another reference may keep the window after it, and the
  // cells would unbind into a dialog gone as that reference let it go.
  if (selection_)
    gtk_multi_selection_set_model(GTK_MULTI_SELECTION(selection_), nullptr);
  gtk_window_destroy(window());
  g_object_unref(window_);
  if (selection_)
    g_object_unref(selection_);
}

void ZpfGtkOptions::run() {
  ZpfGtkModal modal(0);
  modal_ = &modal;
  modal.run(window(), parent_);
  modal_ = nullptr;
}

// ------------------------------------------------------------ the System page

// The file types associated with 7zpfm: upstream's rows (7z.dll's list) as
// this desktop types their files (zpf_desktop_rows), what holds each now,
// 7zpfm or another program.
void ZpfGtkOptions::buildSystemPage(GtkWidget *page) {
  GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *associate = wrappedLabel(zpfTr("Associate 7-Zip with:"));
  gtk_widget_set_hexpand(associate, TRUE);
  gtk_box_append(GTK_BOX(top), associate);
  GtkWidget *user = gtk_button_new_with_label(zpfTr("+").c_str());
  gtk_widget_set_name(user, "AssociateUser");
  GtkWidget *all = gtk_button_new_with_label(zpfTr("+").c_str());
  gtk_widget_set_name(all, "AssociateAll");
  gtk_widget_set_sensitive(all, FALSE);
  gtk_widget_set_tooltip_text(
      all,
      zpfTr(
          "System-wide associations require administrator configuration; only current-user registration is offered.")
          .c_str());
  gtk_box_append(GTK_BOX(top), user);
  gtk_box_append(GTK_BOX(top), all);
  gtk_box_append(GTK_BOX(page), top);
  ZpfDesktopRows *made = nullptr;
  const std::string error = zpfDesktopRows(&made);
  if (!error.empty())
    gtk_label_set_text(GTK_LABEL(error_), error.c_str());
  GtkStringList *extensions = gtk_string_list_new(nullptr);
  for (int64_t i = 0; made && i < zpf_desktop_rows_count(made); ++i) {
    ZpfDesktopRow shown{};
    if (zpf_desktop_rows_get(made, i, &shown) != ZPFM_OK)
      continue;
    const Row row{nonNull(shown.extension), nonNull(shown.type), nonNull(shown.holder), shown.usable != 0};
    ZpfAssociationCell cell{ZPF_ASSOCIATION_CLEAR, 0, ZPF_ASSOCIATION_CLEAR};
    if (row.holder == ZPF_DESKTOP_ID ".desktop")
      cell.state = cell.initial = ZPF_ASSOCIATION_SEVENZIP;
    else if (!row.holder.empty())
      cell = {ZPF_ASSOCIATION_OTHER, 1, ZPF_ASSOCIATION_OTHER};
    // Rows of one file type are one association (tbz and tbz2): the first
    // row's index is their group.
    int64_t group = -1;
    for (size_t j = 0; row.usable && group < 0 && j <= rows_.size(); ++j)
      if (j == rows_.size() || (rows_[j].usable && rows_[j].type == row.type))
        group = int64_t(j);
    rows_.push_back(row);
    associations_.push_back({cell, cell, group});
    gtk_string_list_append(extensions, row.extension.c_str());
  }
  zpf_desktop_rows_free(made);
  selection_ = GTK_SELECTION_MODEL(gtk_multi_selection_new(G_LIST_MODEL(extensions)));
  GtkWidget *view = gtk_column_view_new(GTK_SELECTION_MODEL(g_object_ref(selection_)));
  gtk_widget_set_name(view, "AssociationTypes");
  gtk_column_view_set_reorderable(GTK_COLUMN_VIEW(view), FALSE);
  // The user's login name, as upstream's column names the user
  // (zpf_system_user_name), else "Current User".
  const std::string name =
      zpfSizedString([](char *out, int64_t capacity) { return zpf_system_user_name(out, capacity); });
  const std::string titles[] = {zpfTr("Type"), !name.empty() ? name : zpfTr("Current User"),
                                zpfTr("All users")};
  for (int c = 0; c < 3; ++c) {
    GtkListItemFactory *cells = gtk_signal_list_item_factory_new();
    g_signal_connect_data(
        cells, "setup", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *object, gpointer data) {
          zpfBarrier([&] {
            auto *cell = GTK_COLUMN_VIEW_CELL(object);
            const auto &column = *static_cast<Column *>(data);
            GtkWidget *cellLabel = wrappedLabel("");
            gtk_label_set_wrap(GTK_LABEL(cellLabel), FALSE);
            gtk_widget_set_hexpand(cellLabel, TRUE);
            GtkWidget *child = cellLabel;
            if (column.column == 0) {
              // 7zpfm's icon on a row it holds, as Qt's.
              child = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
              gtk_widget_set_name(child, "associationType");
              GtkWidget *icon = gtk_image_new();
              gtk_image_set_from_resource(GTK_IMAGE(icon), zpfGtkIconPath(16).c_str());
              gtk_box_append(GTK_BOX(child), icon);
              gtk_box_append(GTK_BOX(child), cellLabel);
            } else if (column.column == 1) {
              gtk_widget_set_name(cellLabel, "associationHolder");
              // A click on a row's cell, without Shift, Ctrl or Alt held
              // (upstream's uKeyFlags 0), toggles that row; the row is
              // selected as any click selects it.
              GtkGesture *click = gtk_gesture_click_new();
              gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_PRIMARY);
              g_signal_connect(
                  click, "released",
                  G_CALLBACK(+[](GtkGestureClick *gesture, int, double, double, gpointer data) {
                    zpfBarrier([&] {
                      auto *controller = GTK_EVENT_CONTROLLER(gesture);
                      if (gtk_event_controller_get_current_event_state(controller) &
                          (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_META_MASK | GDK_SUPER_MASK))
                        return;
                      const guint row = cellPosition(gtk_event_controller_get_widget(controller));
                      if (row != GTK_INVALID_LIST_POSITION)
                        static_cast<Column *>(data)->self->toggleRows({int64_t(row)});
                    });
                  }),
                  data);
              gtk_widget_add_controller(cellLabel, GTK_EVENT_CONTROLLER(click));
            }
            g_object_set_data(G_OBJECT(child), "zpf-cell", cell);
            gtk_column_view_cell_set_child(cell, child);
          });
        }),
        new Column{this, c}, Column::drop, GConnectFlags(0));
    g_signal_connect_data(cells, "bind",
                          G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *object, gpointer data) {
                            zpfBarrier([&] {
                              const auto &column = *static_cast<Column *>(data);
                              GtkWidget *child = gtk_column_view_cell_get_child(GTK_COLUMN_VIEW_CELL(object));
                              if (column.column < 2)
                                column.self->bound_[column.column].push_back(child);
                              column.self->showCells();
                            });
                          }),
                          new Column{this, c}, Column::drop, GConnectFlags(0));
    g_signal_connect_data(cells, "unbind",
                          G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *object, gpointer data) {
                            zpfBarrier([&] {
                              const auto &column = *static_cast<Column *>(data);
                              GtkWidget *child = gtk_column_view_cell_get_child(GTK_COLUMN_VIEW_CELL(object));
                              if (column.column < 2) {
                                auto &bound = column.self->bound_[column.column];
                                bound.erase(std::remove(bound.begin(), bound.end(), child), bound.end());
                              }
                            });
                          }),
                          new Column{this, c}, Column::drop, GConnectFlags(0));
    GtkColumnViewColumn *column = gtk_column_view_column_new(titles[c].c_str(), cells);
    gtk_column_view_column_set_resizable(column, TRUE);
    gtk_column_view_column_set_expand(column, c == 0);
    gtk_column_view_append_column(GTK_COLUMN_VIEW(view), column);
    g_object_unref(column);
  }
  // A row 7zpfm cannot take (the system gives its extension to another kind
  // of file) cannot be selected.
  GtkListItemFactory *rowFactory = gtk_signal_list_item_factory_new();
  g_signal_connect(
      rowFactory, "bind", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *object, gpointer data) {
        zpfBarrier([&] {
          auto &self = *static_cast<ZpfGtkOptions *>(data);
          auto *row = GTK_COLUMN_VIEW_ROW(object);
          const guint at = gtk_column_view_row_get_position(row);
          gtk_column_view_row_set_selectable(row, at < self.rows_.size() && self.rows_[at].usable);
        });
      }),
      this);
  gtk_column_view_set_row_factory(GTK_COLUMN_VIEW(view), rowFactory);
  g_object_unref(rowFactory);
  // The list's keys go to the page first, as upstream's OnListKeyDown takes
  // them: Space and Return toggle the selection, or every row with none
  // selected; Ctrl+A and the keypad's "*" select every row 7zpfm can take;
  // +, - and / (on the keypad too) change All users, which is absent here.
  GtkEventController *keys = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
  g_signal_connect(keys, "key-pressed",
                   G_CALLBACK(+[](GtkEventControllerKey *, guint keyval, guint, GdkModifierType state,
                                  gpointer data) -> gboolean {
                     return zpfBarrier([&]() -> gboolean {
                       auto &self = *static_cast<ZpfGtkOptions *>(data);
                       if (state & GDK_ALT_MASK)
                         return FALSE;
                       const bool ctrl = (state & GDK_CONTROL_MASK) != 0;
                       if (ctrl ? keyval == GDK_KEY_a || keyval == GDK_KEY_A
                                : keyval == GDK_KEY_KP_Multiply) {
                         GtkBitset *usable = gtk_bitset_new_empty();
                         for (size_t i = 0; i < self.rows_.size(); ++i)
                           if (self.rows_[i].usable)
                             gtk_bitset_add(usable, guint(i));
                         GtkBitset *every = gtk_bitset_new_range(0, guint(self.rows_.size()));
                         gtk_selection_model_set_selection(self.selection_, usable, every);
                         gtk_bitset_unref(every);
                         gtk_bitset_unref(usable);
                         return TRUE;
                       }
                       if (ctrl)
                         return FALSE;
                       switch (keyval) {
                       case GDK_KEY_space:
                       case GDK_KEY_Return:
                       case GDK_KEY_KP_Enter:
                         self.toggleRows({});
                         return TRUE;
                       case GDK_KEY_plus:
                       case GDK_KEY_KP_Add:
                       case GDK_KEY_minus:
                       case GDK_KEY_KP_Subtract:
                       case GDK_KEY_slash:
                       case GDK_KEY_KP_Divide:
                         return TRUE;
                       default:
                         return FALSE;
                       }
                     });
                   }),
                   this);
  gtk_widget_add_controller(view, keys);
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_widget_set_name(scroll, "associationsArea");
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view);
  gtk_widget_set_vexpand(scroll, TRUE);
  gtk_box_append(GTK_BOX(page), scroll);
  onSignal(user, "clicked", [this] { toggleRows({}); });
  // On Apply each changed type is set once, every one tried, as upstream's
  // OnApply; a row that failed shows its old state again
  // (zpf_association_apply). A failure is said, Apply staying enabled and the
  // window open; out of memory ends 7zpfm (zpfFatal).
  appliers_.push_back([this] {
    struct Setter {
      ZpfGtkOptions *self;
      std::string error;
    } setter{this, {}};
    const ZpfAssociationSet set = [](void *user, const int64_t *rows, int64_t n, int64_t *done) -> int64_t {
      auto &s = *static_cast<Setter *>(user);
      try {
        std::vector<std::string> types, holders;
        for (int64_t i = 0; i < n; ++i) {
          const Row &row = s.self->rows_[size_t(rows[i])];
          const int64_t state = s.self->associations_[size_t(rows[i])].cell.state;
          types.push_back(row.type);
          holders.push_back(state == ZPF_ASSOCIATION_SEVENZIP ? ZPF_DESKTOP_ID ".desktop"
                            : state == ZPF_ASSOCIATION_OTHER  ? row.holder
                                                              : std::string());
        }
        std::vector<ZpfDesktopChange> changes;
        for (size_t i = 0; i < types.size(); ++i)
          changes.push_back({types[i].c_str(), holders[i].empty() ? nullptr : holders[i].c_str()});
        s.error = zpfDesktopSetDefaults(changes.data(), int64_t(changes.size()), done);
        return s.error.empty() ? ZPFM_OK : ZPFM_ERR_IO;
      } catch (const std::bad_alloc &) {
        return ZPFM_ERR_NO_MEM;
      }
    };
    const int64_t applied =
        zpf_association_apply(associations_.data(), int64_t(associations_.size()), set, &setter);
    if (applied == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    showCells();
    if (applied != ZPFM_OK && setter.error.empty())
      setter.error = zpfEngineError(applied);
    return setter.error;
  });
}

// As upstream's ChangeState (zpf_association_choose): the rows chosen, or
// the selection, every row with none selected, with their types' other rows.
void ZpfGtkOptions::toggleRows(std::vector<int64_t> chosen) {
  if (chosen.empty() && selection_) {
    GtkBitset *set = gtk_selection_model_get_selection(selection_);
    GtkBitsetIter at;
    guint position = 0;
    for (bool more = gtk_bitset_iter_init_first(&at, set, &position); more;
         more = gtk_bitset_iter_next(&at, &position))
      chosen.push_back(int64_t(position));
    gtk_bitset_unref(set);
  }
  // No row that could change is nothing to do; another failure is said, and
  // out of memory ends 7zpfm (zpfFatal).
  const int64_t chose = zpf_association_choose(associations_.data(), int64_t(associations_.size()),
                                               chosen.data(), int64_t(chosen.size()), 1);
  if (chose == ZPFM_ERR_NO_MEM)
    throw std::bad_alloc();
  if (chose != ZPFM_OK) {
    if (chose != ZPFM_ERR_NOT_FOUND)
      gtk_label_set_text(GTK_LABEL(error_), zpfEngineError(chose).c_str());
    return;
  }
  showCells();
  dirty();
}

std::string ZpfGtkOptions::holderShown(guint row) const {
  if (row >= associations_.size())
    return {};
  const int64_t state = associations_[row].cell.state;
  return state == ZPF_ASSOCIATION_SEVENZIP ? "7zpfm"
         : state == ZPF_ASSOCIATION_OTHER  ? rows_[row].holder
                                           : "";
}

// Each cell shown as its row stands: the Type's extension, with 7zpfm's icon
// on a row it holds and why a row 7zpfm cannot take is disabled; who holds it
// for this user.
void ZpfGtkOptions::showCells() {
  for (GtkWidget *child : bound_[0]) {
    const guint row = cellPosition(child);
    if (row >= rows_.size())
      continue;
    GtkWidget *icon = gtk_widget_get_first_child(child), *text = gtk_widget_get_last_child(child);
    gtk_widget_set_visible(icon, associations_[row].cell.state == ZPF_ASSOCIATION_SEVENZIP);
    gtk_label_set_text(GTK_LABEL(text), rows_[row].extension.c_str());
    gtk_widget_set_sensitive(child, rows_[row].usable);
    gtk_widget_set_tooltip_text(child, rows_[row].usable ? nullptr
                                                         : zpfFrontendText(ZPF_FRONTEND_TEXT_FILE_TYPE,
                                                                           rows_[row].extension.c_str(),
                                                                           rows_[row].type.c_str())
                                                               .c_str());
  }
  for (GtkWidget *child : bound_[1]) {
    const guint row = cellPosition(child);
    if (row >= rows_.size())
      continue;
    gtk_label_set_text(GTK_LABEL(child), holderShown(row).c_str());
    gtk_widget_set_sensitive(child, rows_[row].usable);
  }
}

// ------------------------------------------------------------- the 7-Zip page

// As upstream's: the shell menu (here Dolphin's service menus), Cascaded,
// Icons, Eliminate duplication and the list of items, all saved on Apply,
// each only once changed.
void ZpfGtkOptions::buildMenuPage(GtkWidget *page, const std::vector<ZpfOptionsRow> &rows) {
  for (const auto &row : rows) {
    const std::string key = row.key;
    if (!std::strcmp(row.kind, "shell")) {
      // Menus that cannot be looked for show as off, and why is said.
      std::string unread;
      integrate_ = addCheck(page, row.name, zpfTr(row.label), zpfDesktopMenuInstalled(&unread));
      if (!unread.empty())
        gtk_label_set_text(GTK_LABEL(error_), unread.c_str());
      onSignal(integrate_, "toggled", [this] {
        menuChanged_ = true;
        dirty();
      });
    } else if (!std::strcmp(row.kind, "check")) {
      GtkWidget *box = addCheck(page, row.name, zpfTr(row.label), read(row.key, row.type).number != 0);
      if (!std::strcmp(row.id, "IDX_SYSTEM_CASCADED_MENU"))
        cascaded_ = box;
      else if (!std::strcmp(row.id, "IDX_SYSTEM_ICON_IN_MENU"))
        icons_ = box;
      // The service menus follow every control but Eliminate duplication.
      const bool menus = std::strcmp(row.id, "IDX_EXTRACT_ELIM_DUP") != 0;
      onSignal(box, "toggled", [this, box, key, menus] {
        menuChanged_ = menuChanged_ || menus;
        draft(key, {ZPFM_SETTING_BOOL, isOn(box) ? 1 : 0});
      });
    } else if (!std::strcmp(row.kind, "list")) {
      gtk_box_append(GTK_BOX(page), wrappedLabel(zpfTr(row.label)));
      GtkWidget *list = gtk_list_box_new();
      gtk_widget_set_name(list, row.name);
      gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
      const int64_t flags = read(row.key, row.type).number;
      for (int64_t i = 0;; ++i) {
        int64_t bit = 0;
        const std::string rowWords = zpfCoreText(zpf_context_menu_row, i, &bit);
        if (rowWords.empty())
          break;
        GtkWidget *shellItem = gtk_check_button_new_with_label(rowWords.c_str());
        g_object_set_data(G_OBJECT(shellItem), "zpf-bit", GINT_TO_POINTER(int(bit)));
        gtk_check_button_set_active(GTK_CHECK_BUTTON(shellItem), (flags & bit) != 0);
        gtk_list_box_append(GTK_LIST_BOX(list), shellItem);
        items_.push_back(shellItem);
        onSignal(shellItem, "toggled", [this, key] {
          menuChanged_ = true;
          draft(key, {ZPFM_SETTING_U32, menuFlags()});
        });
      }
      GtkWidget *scroll = gtk_scrolled_window_new();
      gtk_widget_set_name(scroll, "contextMenuArea");
      gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
      gtk_widget_set_vexpand(scroll, TRUE);
      gtk_box_append(GTK_BOX(page), scroll);
    }
  }
  if (!integrate_ || items_.empty() || !cascaded_ || !icons_)
    return;
  // On Apply, after the values are saved: the service menus installed,
  // removed, or written again as the page now sets them.
  appliers_.push_back([this] {
    if (!menuChanged_)
      return std::string();
    // Menus that cannot be looked for are not taken for none: why is said,
    // nothing is reported as done, and the next Apply tries again.
    std::string error;
    if (!isOn(integrate_)) {
      if (zpfDesktopMenuInstalled(&error) && (error = zpfDesktopMenuRemove()).empty())
        status_ = zpfTr("Dolphin actions removed. Restart Dolphin if needed.");
    } else if ((error = zpfDesktopMenuInstall(menuFlags(), isOn(cascaded_), isOn(icons_))).empty()) {
      // No checked item Dolphin can show: its files are removed.
      const bool installed = zpfDesktopMenuInstalled(&error);
      if (error.empty())
        status_ = installed ? zpfTr("Dolphin actions installed. Restart Dolphin if needed.")
                            : zpfTr("Dolphin actions removed. Restart Dolphin if needed.");
    }
    menuChanged_ = !error.empty();
    return error;
  });
}

// The checked rows' bits, as upstream writes them.
int64_t ZpfGtkOptions::menuFlags() const {
  int64_t chosen = 0;
  for (GtkWidget *item : items_)
    if (isOn(item))
      chosen |= int64_t(uint32_t(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(item), "zpf-bit"))));
  return chosen;
}

// ----------------------------------------------------------- the Folders page

// The working folder and the Trash.
void ZpfGtkOptions::buildFoldersPage(GtkWidget *page, const std::vector<ZpfOptionsRow> &rows) {
  // As archive updates read them (NWorkDir::CInfo::Load): with no mode saved,
  // the defaults, a lone saved TempRemovableOnly included.
  ZpfWorkDirOptions work{};
  const char *workFailed = nullptr;
  if (const int64_t r = zpf_work_dir_options(ZPF_CALL(link_, settings_get), &work, &workFailed); r != ZPFM_OK)
    fail(ZPF_SETTINGS_FAILED_READ, workFailed, r);
  // The words Linux adds to the page's check boxes.
  const std::map<std::string, const char *> tips = {
      {"IDX_FOLDERS_WORK_FOR_REMOVABLE",
       ZPF_TEXT(
           "Linux kernel removable block devices only. Fixed or unknown storage (including network, overlay and device mapper) uses the output folder. Uncheck to apply the working folder everywhere.")},
      {"ZPF_FOLDERS_USE_TRASH",
       ZPF_TEXT(
           "Unchecked: permanently delete after confirmation. Shift+Delete always requests permanent deletion. Trash failures never fall back to permanent deletion.")}};
  // Each keyed control, in the table's order; the radios by the value each
  // sets, and the path's field and "..." by the radio that enables them.
  struct Control {
    ZpfOptionsRow row;
    GtkWidget *widget;
  };
  std::vector<Control> controls;
  std::vector<std::pair<GtkWidget *, int64_t>> radios, enabled;
  for (const auto &row : rows) {
    if (!std::strcmp(row.kind, "text")) {
      gtk_box_append(GTK_BOX(page), wrappedLabel(zpfTr(row.label)));
    } else if (!std::strcmp(row.kind, "radio")) {
      GtkWidget *button = gtk_check_button_new_with_label(zpfTr(row.label).c_str());
      gtk_widget_set_name(button, row.name);
      if (!radios.empty())
        gtk_check_button_set_group(GTK_CHECK_BUTTON(button), GTK_CHECK_BUTTON(radios.front().first));
      gtk_check_button_set_active(GTK_CHECK_BUTTON(button), row.value == work.mode);
      gtk_box_append(GTK_BOX(page), button);
      radios.push_back({button, row.value});
      controls.push_back({row, button});
    } else if (!std::strcmp(row.kind, "path")) {
      GtkWidget *field = gtk_entry_new();
      gtk_widget_set_name(field, row.name);
      gtk_widget_set_direction(field, GTK_TEXT_DIR_LTR);
      if (work.path_saved)
        gtk_editable_set_text(GTK_EDITABLE(field), read(row.key, row.type).text.c_str());
      GtkWidget *browse = gtk_button_new_with_label(zpfTr("...").c_str());
      gtk_widget_set_name(browse, "WorkDirBrowse");
      addFieldRow(page, field, browse);
      // Enabled with its radio (Specified) only.
      for (GtkWidget *w : {field, browse}) {
        gtk_widget_set_sensitive(w, work.mode == row.value);
        enabled.push_back({w, row.value});
      }
      controls.push_back({row, field});
      // Upstream's instruction (IDS_FOLDERS_SET_WORK_PATH_TITLE) as the
      // chooser's title, starting at the path.
      onSignal(browse, "clicked", [this, field] { choose(field, true, entryText(field)); });
    } else if (!std::strcmp(row.kind, "check")) {
      GtkWidget *box =
          addCheck(page, row.name, zpfTr(row.label),
                   row.group != 0 ? work.removable_only != 0 : read(row.key, row.type).number != 0);
      if (const auto tip = tips.find(row.id); tip != tips.end())
        gtk_widget_set_tooltip_text(box, zpfTr(tip->second).c_str());
      controls.push_back({row, box});
    }
  }
  // A control's value: a radio's key the value of the one chosen.
  const auto value = [radios](const Control &c) -> Draft {
    if (!std::strcmp(c.row.kind, "radio")) {
      int64_t mode = 0;
      for (const auto &[button, set] : radios)
        if (isOn(button))
          mode = set;
      return {c.row.type, mode};
    }
    if (!std::strcmp(c.row.kind, "path"))
      return {c.row.type, 0, entryText(c.widget)};
    return {c.row.type, isOn(c.widget) ? 1 : 0};
  };
  // A change saves its control, or every control of its group together, as
  // upstream's OnApply.
  for (const Control &c : controls) {
    const auto save = [this, controls, value, c] {
      for (const Control &other : controls)
        if (c.row.group != 0 ? other.row.group == c.row.group : other.widget == c.widget)
          draft(other.row.key, value(other));
    };
    if (!std::strcmp(c.row.kind, "path"))
      onSignal(c.widget, "changed", save);
    else if (!std::strcmp(c.row.kind, "radio"))
      // A radio tells of the one it leaves too: the one chosen acts.
      onSignal(c.widget, "toggled", [save, enabled, c] {
        if (!isOn(c.widget))
          return;
        for (const auto &[w, by] : enabled)
          gtk_widget_set_sensitive(w, by == c.row.value);
        save();
      });
    else
      onSignal(c.widget, "toggled", save);
  }
  gtk_box_append(
      GTK_BOX(page),
      wrappedLabel(zpfTr(
          "Removable-only uses the kernel block-device flag, not USB transport or mount location. Unknown storage stays in the output folder.")));
}

// ------------------------------------------------------------ the Editor page

// The programs View, Edit and Diff start.
void ZpfGtkOptions::buildEditorPage(GtkWidget *page, const std::vector<ZpfOptionsRow> &rows) {
  for (const auto &row : rows) {
    if (std::strcmp(row.kind, "program"))
      continue;
    gtk_box_append(GTK_BOX(page), wrappedLabel(zpfTr(row.label)));
    GtkWidget *field = gtk_entry_new();
    gtk_widget_set_name(field, row.name);
    gtk_widget_set_direction(field, GTK_TEXT_DIR_LTR);
    gtk_editable_set_text(GTK_EDITABLE(field), read(row.key, row.type).text.c_str());
    GtkWidget *browse = gtk_button_new_with_label(zpfTr("...").c_str());
    gtk_widget_set_name(browse, (std::string(row.name) + "Browse").c_str());
    addFieldRow(page, field, browse);
    onSignal(field, "changed", [this, key = std::string(row.key), field] {
      draft(key, {ZPFM_SETTING_STRING, 0, entryText(field)});
    });
    // As upstream's: the chooser starts at the field's program, and the path
    // chosen replaces the whole command (zpf_command_browse_start, _chosen).
    onSignal(browse, "clicked", [this, field] {
      const std::string command = entryText(field), search = zpfEnvironmentBytes("PATH");
      choose(field, false, zpfSizedString([&](char *out, int64_t capacity) {
               return zpf_command_browse_start(command.c_str(), search.c_str(), out, capacity);
             }));
    });
  }
}

// A "..."'s chooser: the working folder's, with upstream's instruction as its
// title, starting there, or a program's, the program shown in its folder, a
// bare name as the name; each path given as the system's bytes.
void ZpfGtkOptions::choose(GtkWidget *field, bool folder, const std::string &start) {
  if (browsing_) {
    g_cancellable_cancel(browsing_);
    g_object_unref(browsing_);
  }
  browsing_ = g_cancellable_new();
  g_object_set_data(G_OBJECT(browsing_), "zpf-dialog", this);
  g_object_set_data(G_OBJECT(browsing_), "zpf-field", field);
  g_object_set_data(G_OBJECT(browsing_), "zpf-folder", GINT_TO_POINTER(folder ? 1 : 0));
  GtkFileDialog *chooser = gtk_file_dialog_new();
  gtk_file_dialog_set_title(chooser,
                            zpfTr(folder ? ZPF_TEXT("Specify a location for temporary archive files.")
                                         : ZPF_TEXT("Select application"))
                                .c_str());
  gtk_file_dialog_set_modal(chooser, TRUE);
  if (!start.empty() && start[0] == '/') {
    GFile *at = g_file_new_for_path(zpfNative(start.c_str()).c_str());
    if (folder)
      gtk_file_dialog_set_initial_folder(chooser, at);
    else
      gtk_file_dialog_set_initial_file(chooser, at);
    g_object_unref(at);
  } else if (!folder && !start.empty()) {
    gtk_file_dialog_set_initial_name(chooser, start.c_str());
  }
  GFile *probed = nullptr;
  if (zpfGtkSeams().choosing && zpfGtkSeams().choosing(chooser, &probed)) {
    if (probed) {
      take(field, folder, probed);
      g_object_unref(probed);
    }
    g_object_unref(chooser);
    return;
  }
  if (folder)
    gtk_file_dialog_select_folder(chooser, window(), browsing_, chosen, g_object_ref(browsing_));
  else
    gtk_file_dialog_open(chooser, window(), browsing_, chosen, g_object_ref(browsing_));
}

void ZpfGtkOptions::chosen(GObject *chooser, GAsyncResult *result, gpointer cancellable) {
  zpfBarrier([&] {
    const bool folder = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(cancellable), "zpf-folder")) != 0;
    GError *error = nullptr;
    GFile *file = folder ? gtk_file_dialog_select_folder_finish(GTK_FILE_DIALOG(chooser), result, &error)
                         : gtk_file_dialog_open_finish(GTK_FILE_DIALOG(chooser), result, &error);
    // A window gone first cancelled the chooser: nothing is left to fill.
    auto *dialog = g_cancellable_is_cancelled(G_CANCELLABLE(cancellable))
                       ? nullptr
                       : static_cast<ZpfGtkOptions *>(g_object_get_data(G_OBJECT(cancellable), "zpf-dialog"));
    if (dialog && file) {
      dialog->take(GTK_WIDGET(g_object_get_data(G_OBJECT(cancellable), "zpf-field")), folder, file);
    } else if (dialog && error && !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
               !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED)) {
      // A chooser that could not show is said, in the toolkit's words.
      zpfBox(dialog->window(), zpfTr("Options"), error->message);
    }
    if (file)
      g_object_unref(file);
    if (error)
      g_error_free(error);
    g_object_unref(chooser);
    g_object_unref(cancellable);
  });
}

// The choice in field, the system's bytes taken as text: a folder as it is,
// a program as the command it makes, which an empty one leaves as it was;
// one with no local path is said, the field kept.
void ZpfGtkOptions::take(GtkWidget *field, bool folder, GFile *file) {
  std::string chosen;
  if (!zpfChosenPath(window(), zpfTr("Options"), file, &chosen))
    return;
  const std::string command = folder ? chosen : zpfSizedString([&](char *out, int64_t capacity) {
    return zpf_command_browse_chosen(chosen.c_str(), out, capacity);
  });
  if (!command.empty())
    gtk_editable_set_text(GTK_EDITABLE(field), command.c_str());
}

// ---------------------------------------------------------- the Settings page

// The panels' preferences and the dictionary limit.
void ZpfGtkOptions::buildSettingsPage(GtkWidget *page, const std::vector<ZpfOptionsRow> &rows) {
  // The words Linux adds to some of the page's controls.
  const std::map<std::string, const char *> tips = {
      {"IDX_SETTINGS_LARGE_PAGES",
       ZPF_TEXT(
           "After Apply, eligible new engine allocations try reserved Linux hugetlb pages, with ordinary-page fallback. Requires a configured pool and permission; transparent huge pages are not explicit hugetlb support. Existing allocations are unchanged.")},
      {"IDX_SETTINGS_ALTERNATIVE_SELECTION",
       ZPF_TEXT(
           "Keep marks while moving focus. Insert toggles a mark, then advances. Shift selects a range.")},
      {"ZPF_SETTINGS_DRAG_COMPATIBILITY",
       ZPF_TEXT(
           "Leave unchecked for extraction after dropping into Dolphin or compatible KDE applications. Enable for applications that do not accept that drag type.")}};
  for (const auto &row : rows) {
    const std::string key = row.key;
    if (!std::strcmp(row.kind, "check")) {
      GtkWidget *box = addCheck(page, row.name, zpfTr(row.label), read(row.key, row.type).number != 0);
      onSignal(box, "toggled", [this, key, box] { draft(key, {ZPFM_SETTING_BOOL, isOn(box) ? 1 : 0}); });
      if (const auto tip = tips.find(row.id); tip != tips.end())
        gtk_widget_set_tooltip_text(box, zpfTr(tip->second).c_str());
      if (!std::strcmp(row.id, "IDX_SETTINGS_ALTERNATIVE_SELECTION"))
        gtk_widget_set_margin_bottom(box, 12);
    } else if (!std::strcmp(row.kind, "text")) {
      GtkWidget *textRow = wrappedLabel(zpfTr(row.label));
      gtk_widget_set_margin_top(textRow, 12);
      gtk_box_append(GTK_BOX(page), textRow);
    } else if (!std::strcmp(row.kind, "limit")) {
      // Upstream's dictionary limit control: the buttons from least to the
      // RAM less 1 GB, a value typed from 0 (read back as no limit) to
      // 1 << 30, and the RAM after the field (zpf_memory_limit_field). The
      // check box is upstream's colon, untranslated.
      int64_t most = 64, typed = int64_t(1) << 30;
      const std::string unit = zpfCoreText(zpf_memory_limit_field, &most, &typed);
      GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
      GtkWidget *limited = gtk_check_button_new_with_label(row.label);
      gtk_widget_set_name(limited, row.name);
      limit_ = std::make_unique<ZpfGtkLimit>("MemLimit", row.least, most);
      const int64_t saved = read(row.key, row.type).number;
      gtk_check_button_set_active(GTK_CHECK_BUTTON(limited), saved != 0);
      gtk_editable_set_text(GTK_EDITABLE(limit_->field),
                            std::to_string(saved != 0 ? std::min(saved, typed) : row.value).c_str());
      limit_->enable(saved != 0);
      for (GtkWidget *w : {limited, limit_->field, limit_->lower, limit_->higher})
        gtk_box_append(GTK_BOX(line), w);
      gtk_box_append(GTK_BOX(line), gtk_label_new(unit.c_str()));
      gtk_box_append(GTK_BOX(page), line);
      // Checked, the value typed, which Apply refuses unless the core takes
      // it (zpf_memory_limit_parse); unchecked, no limit.
      const auto save = [this, key, limited] {
        Draft value{ZPFM_SETTING_U32, 0};
        if (isOn(limited))
          value.valid = zpf_memory_limit_parse(entryText(limit_->field).c_str(), &value.number) == ZPFM_OK;
        draft(key, value);
      };
      onSignal(limited, "toggled", [this, limited, save] {
        limit_->enable(isOn(limited));
        save();
      });
      onSignal(limit_->field, "changed", save);
    }
  }
  GtkWidget *note = wrappedLabel(zpfTr(
      "Applies to RAR5/RAR7 dictionary requests above 1 GiB. Unchecked uses the 4 GiB handler default. Larger requests are refused. Other formats and total application RAM are not limited."));
  gtk_widget_set_name(note, "MemoryLimitScope");
  gtk_box_append(GTK_BOX(page), note);
}

// ---------------------------------------------------------- the Language page

// The core's list, as upstream's LangPage (zpf_language_list_open): every
// catalogue is read, and those that do not load are named in upstream's
// "Error in Lang file" when the page is first shown; each entry's
// information, as upstream's ShowLangInfo shows the selected one's.
void ZpfGtkOptions::buildLanguagePage(GtkWidget *page, const std::vector<ZpfOptionsRow> &rows) {
  if (rows.empty() || std::strcmp(rows[0].kind, "language"))
    return;
  const ZpfOptionsRow &row = rows[0];
  languagePage_ = page;
  gtk_box_append(GTK_BOX(page), wrappedLabel(zpfTr(row.label)));
  const std::string stored = read(row.key, row.type).text;
  // The system's languages unread: no list, and why, as for a list that
  // cannot be made.
  int64_t unread = ZPFM_OK;
  const ZpfGtkCatalogues catalogues(ZPFM_OK, stored, zpfSystemLanguages(&unread));
  ZpfLanguageList *list = nullptr;
  const int64_t listed = unread != ZPFM_OK ? unread : zpf_language_list_open(catalogues.request(), &list);
  // Each entry's label, its value (the drop-down's "zpf-values") and its
  // information.
  GtkStringList *labels = gtk_string_list_new(nullptr), *values = gtk_string_list_new(nullptr);
  auto infos = std::make_shared<std::vector<std::string>>();
  guint selected = GTK_INVALID_LIST_POSITION;
  if (listed == ZPFM_OK) {
    for (int64_t k = 0; k < zpf_language_list_count(list); ++k) {
      gtk_string_list_append(labels, zpfCoreText(zpf_language_list_label, list, k).c_str());
      gtk_string_list_append(values, zpfSizedString([&](char *out, int64_t capacity) {
                                       return zpf_language_list_value(list, k, out, capacity);
                                     }).c_str());
      infos->push_back(zpfCoreText(zpf_language_list_info, list, k));
    }
    selected = guint(zpf_language_list_selected(list));
    languageTitle_ = zpfCoreText(zpf_language_list_error_text, list, int64_t(0));
    languageError_ = zpfCoreText(zpf_language_list_error_text, list, int64_t(1));
    zpf_language_list_close(list);
  }
  GtkWidget *language = gtk_drop_down_new(G_LIST_MODEL(labels), nullptr);
  gtk_widget_set_name(language, row.name);
  g_object_set_data_full(G_OBJECT(language), "zpf-values", values, g_object_unref);
  if (listed == ZPFM_OK) {
    gtk_drop_down_set_selected(GTK_DROP_DOWN(language), selected);
  } else {
    gtk_widget_set_sensitive(language, FALSE);
    gtk_label_set_text(GTK_LABEL(error_), zpfEngineError(listed).c_str());
  }
  gtk_box_append(GTK_BOX(page), language);
  GtkWidget *info = wrappedLabel(selected < infos->size() ? (*infos)[selected] : std::string());
  gtk_widget_set_name(info, "LanguageInfo");
  gtk_label_set_selectable(GTK_LABEL(info), TRUE);
  gtk_widget_set_valign(info, GTK_ALIGN_START);
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_widget_set_name(scroll, "languageInfoArea");
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), info);
  gtk_widget_set_vexpand(scroll, TRUE);
  gtk_box_append(GTK_BOX(page), scroll);
  gtk_box_append(GTK_BOX(page), wrappedLabel(zpfFrontendText(ZPF_FRONTEND_TEXT_LANGUAGE_RESTART)));
  onSignal(language, "notify::selected", [this, language, info, values, infos, key = std::string(row.key)] {
    const guint at = gtk_drop_down_get_selected(GTK_DROP_DOWN(language));
    if (at >= infos->size())
      return;
    gtk_label_set_text(GTK_LABEL(info), (*infos)[at].c_str());
    draft(key, {ZPFM_SETTING_STRING, 0, gtk_string_list_get_string(values, at)});
  });
}
