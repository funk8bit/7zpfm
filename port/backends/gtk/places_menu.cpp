/* places_menu.cpp — Favorites and Folders History, as Qt's places_menu.cpp
 * projects them from the core's places: the bookmarks' rows the core words
 * (zpf_places_menu_row, zpf_places_caption) and upstream's ListViewDialog
 * for the history (W-23). */
#include "menu_bar.h"

#include "localisation.h"
#include "message.h"
#include "panel.h"
#include "seams.h"
#include "../../abi/places/zpfm_places.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

// A label as a GTK menu shows it: no mnemonic, a '_' doubled.
std::string plain(const std::string &text) {
  std::string out;
  for (const char c : text)
    out += c == '_' ? std::string("__") : std::string(1, c);
  return out;
}

// A stored place as the Favorites menu shows it (zpf_places_caption), the
// volume list and an entry that does not open in the core's words; the
// history lists a path whole, as upstream's.
std::string caption(const std::string &stored, bool menu) {
  int64_t kind = ZPF_PLACE_PATH;
  const std::string text = zpfCoreText(
      [&kind](const char *place, ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
        return zpf_places_caption(place, &kind, lookup, user, out, capacity);
      },
      stored.c_str());
  if (text.empty())
    return stored;
  return kind != ZPF_PLACE_PATH || menu ? text : stored;
}

// A bookmark row's words (zpf_places_menu_row) and its key as GTK writes one.
std::string rowText(int64_t row, int64_t index) {
  return zpfCoreText(
      [](int64_t r, int64_t i, ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
        const char *key = nullptr;
        return zpf_places_menu_row(r, i, nullptr, &key, lookup, user, out, capacity);
      },
      row, index);
}
std::string rowKey(int64_t row, int64_t index) {
  const char *key = nullptr;
  return zpf_places_menu_row(row, index, "", &key, nullptr, nullptr, nullptr, 0) >= 0 && key ? key : "";
}
std::string rowAccel(int64_t row, int64_t index) {
  std::string text = rowKey(row, index), accel;
  if (text.empty())
    return {};
  for (const auto &named : {std::make_pair("Alt+", "<Alt>"), std::make_pair("Shift+", "<Shift>")})
    for (size_t at; (at = text.find(named.first)) != std::string::npos;) {
      text.erase(at, std::strlen(named.first));
      accel += named.second;
    }
  return accel + text;
}

std::string actionOf(int64_t row, int64_t index) {
  return std::string(row == ZPF_PLACES_MENU_SET ? "set-" : "open-") + std::to_string(index);
}

// A window's answer, once given, and the loop that waits for it.
struct Answer {
  GMainLoop *loop = nullptr;
  bool given = false, ok = false;
};
void endWith(Answer &a, bool ok) {
  if (a.given)
    return;
  a.given = true;
  a.ok = ok;
  g_main_loop_quit(a.loop);
}
// Runs window modally until it is answered (the seam may answer it first).
bool waitFor(GtkWindow *window, Answer &a) {
  a.given = false;
  gtk_window_present(window);
  if (zpfGtkSeams().asking)
    zpfGtkSeams().asking(window);
  if (!a.given)
    g_main_loop_run(a.loop);
  return a.ok;
}
GtkWidget *margins(GtkWidget *box) {
  gtk_widget_set_margin_start(box, 12);
  gtk_widget_set_margin_end(box, 12);
  gtk_widget_set_margin_top(box, 12);
  gtk_widget_set_margin_bottom(box, 12);
  return box;
}
// Escape and the close button are Cancel, as upstream's dialogs.
void cancelling(GtkWidget *window, Answer &a) {
  GtkEventController *keys = gtk_shortcut_controller_new();
  gtk_shortcut_controller_add_shortcut(
      GTK_SHORTCUT_CONTROLLER(keys),
      gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_Escape, GdkModifierType(0)),
                       gtk_named_action_new("window.close")));
  gtk_widget_add_controller(window, keys);
  g_signal_connect(window, "close-request", G_CALLBACK(+[](GtkWindow *, gpointer data) -> gboolean {
                     return zpfBarrier([&]() -> gboolean {
                       endWith(*static_cast<Answer *>(data), false);
                       return TRUE;
                     });
                   }),
                   &a);
}

// The selected entry in upstream's EditDialog (ShowItemInfo): untitled, for
// a one-column list, read-only and unwrapped with scroll bars (its
// WS_HSCROLL), with only a Close button.
void showDetails(GtkWindow *parent, const std::string &text) {
  GtkWidget *window = gtk_window_new();
  gtk_widget_set_name(window, "foldersHistoryDetails");
  zpfSetWindowTitle(GTK_WINDOW(window), "");
  gtk_window_set_modal(GTK_WINDOW(window), TRUE);
  gtk_window_set_transient_for(GTK_WINDOW(window), parent);
  gtk_window_set_default_size(GTK_WINDOW(window), 500, 250);
  GtkWidget *content = margins(gtk_box_new(GTK_ORIENTATION_VERTICAL, 6));
  GtkWidget *view = gtk_text_view_new();
  gtk_widget_set_name(view, "details");
  gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_NONE);
  gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)), text.c_str(), -1);
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_widget_set_vexpand(scroll, TRUE);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view);
  GtkWidget *close = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Close")).c_str());
  gtk_widget_set_name(close, "close");
  gtk_widget_set_halign(close, GTK_ALIGN_END);
  gtk_box_append(GTK_BOX(content), scroll);
  gtk_box_append(GTK_BOX(content), close);
  gtk_window_set_child(GTK_WINDOW(window), content);
  Answer a;
  a.loop = g_main_loop_new(nullptr, FALSE);
  cancelling(window, a);
  g_signal_connect(close, "clicked", G_CALLBACK(+[](GtkButton *, gpointer data) {
                     zpfBarrier([&] { endWith(*static_cast<Answer *>(data), false); });
                   }),
                   &a);
  waitFor(GTK_WINDOW(window), a);
  gtk_window_destroy(GTK_WINDOW(window));
  g_main_loop_unref(a.loop);
}

// Folders History's window and what it holds: each row's stored value, its
// text what the row shows, which Copy and the details take, as upstream's
// (ListViewDialog.cpp).
struct History {
  Answer answer;
  GtkWidget *window = nullptr, *list = nullptr;
  GtkStringList *rows = nullptr;
  GtkMultiSelection *selection = nullptr;
  std::vector<std::string> stored, shown;
  bool changed = false;
  // The row the focus is in, or was in last, the one OK opens, as upstream's
  // GetFocusedItem (OnOK); -1 for none.
  int64_t focused = -1;
  std::vector<guint> selected() const {
    std::vector<guint> out;
    GtkBitset *set = gtk_selection_model_get_selection(GTK_SELECTION_MODEL(selection));
    GtkBitsetIter at;
    guint row = 0;
    for (bool more = gtk_bitset_iter_init_first(&at, set, &row); more; more = gtk_bitset_iter_next(&at, &row))
      out.push_back(row);
    gtk_bitset_unref(set);
    return out;
  }
  void details() {
    const auto rows = selected();
    if (rows.size() == 1)
      showDetails(GTK_WINDOW(window), shown[rows[0]]);
  }
  // Delete: the selected rows go, saved only on OK; the row where the first
  // was is focused and selected, as upstream's DeleteItems.
  void remove() {
    const auto rows = selected();
    if (rows.empty())
      return;
    for (auto row = rows.rbegin(); row != rows.rend(); ++row) {
      stored.erase(stored.begin() + *row);
      shown.erase(shown.begin() + *row);
      gtk_string_list_remove(this->rows, *row);
    }
    changed = true;
    focused = stored.empty() ? -1 : std::min<int64_t>(rows.front(), int64_t(stored.size()) - 1);
    if (focused >= 0)
      gtk_list_view_scroll_to(GTK_LIST_VIEW(list), guint(focused),
                              GtkListScrollFlags(GTK_LIST_SCROLL_FOCUS | GTK_LIST_SCROLL_SELECT), nullptr);
  }
  // Ctrl+C or Ctrl+Insert: the selected rows' text, a line each.
  void copy() const {
    std::string text;
    for (const guint row : selected())
      text += shown[row] + "\n";
    gdk_clipboard_set_text(gtk_widget_get_clipboard(list), text.c_str());
  }
};

bool altHeld(GtkWidget *widget) {
  GdkSeat *seat = gdk_display_get_default_seat(gtk_widget_get_display(widget));
  GdkDevice *keyboard = seat ? gdk_seat_get_keyboard(seat) : nullptr;
  return keyboard && (gdk_device_get_modifier_state(keyboard) & GDK_ALT_MASK);
}

} // namespace

// ------------------------------------------------------------- Favorites

void ZpfGtkMenuBar::buildPlaces(GMenu *setters, GMenu *openers) {
  for (int64_t i = 0; i < ZPFM_BOOKMARK_COUNT; ++i)
    for (const int64_t row : {ZPF_PLACES_MENU_SET, ZPF_PLACES_MENU_OPEN}) {
      const std::string name = actionOf(row, i);
      GSimpleAction *action = g_simple_action_new(name.c_str(), nullptr);
      g_simple_action_set_enabled(action, FALSE);
      g_signal_connect(action, "activate", G_CALLBACK(+[](GSimpleAction *chosen, GVariant *, gpointer bar) {
                         zpfBarrier([&] {
                           const char *named = g_action_get_name(G_ACTION(chosen));
                           const bool keep = named[0] == 's';
                           static_cast<ZpfGtkMenuBar *>(bar)->bookmark(
                               int(std::strtol(std::strchr(named, '-') + 1, nullptr, 10)), keep);
                         });
                       }),
                       this);
      g_action_map_add_action(G_ACTION_MAP(places_), G_ACTION(action));
      g_object_unref(action);
      const std::string label = row == ZPF_PLACES_MENU_SET ? plain(rowText(row, i)) : "-";
      GMenuItem *made = g_menu_item_new(label.c_str(), ("places." + name).c_str());
      g_menu_item_set_attribute(made, "zpf-place", "s", name.c_str());
      g_menu_item_set_attribute(made, "zpf-hint", "s", rowKey(row, i).c_str());
      if (const std::string accel = rowAccel(row, i); !accel.empty())
        g_menu_item_set_attribute(made, "accel", "s", accel.c_str());
      g_menu_append_item(row == ZPF_PLACES_MENU_SET ? setters : openers, made);
      g_object_unref(made);
    }
  openerLabels_.assign(size_t(ZPFM_BOOKMARK_COUNT), "-");
  // Their keys' handlers (buildKeys: "places-set-<n>", "places-open-<n>").
  for (int64_t i = 0; i < ZPFM_BOOKMARK_COUNT; ++i)
    for (const int64_t row : {ZPF_PLACES_MENU_SET, ZPF_PLACES_MENU_OPEN})
      handlers_[std::string("places-") + actionOf(row, i)] = [this, i, keep = row == ZPF_PLACES_MENU_SET] {
        bookmark(int(i), keep);
      };
}

// Each row enabled while the bookmarks can be read, each opener worded as
// its bookmark is kept (a row changed only when its words did). Bookmarks
// that are there and cannot be read (a damaged record, say) leave the rows
// enabled too, worded "-": one used then says why (bookmark), where Qt's and
// Swift's rows say it in a tooltip, which a GTK menu row has none of.
void ZpfGtkMenuBar::refreshPlaces() {
  if (!openers_)
    return;
  std::vector<std::string> paths;
  const bool available = panel_->folder() && link_ && (link_->caps & ZPFM_CAP_COMMANDS);
  const int64_t result = available ? panel_->places(ZPFM_PLACES_BOOKMARKS, &paths) : ZPFM_ERR_NOT_SUPPORTED;
  const bool ready = result == ZPFM_OK && paths.size() == size_t(ZPFM_BOOKMARK_COUNT);
  placesUnread_ = ready || result == ZPFM_ERR_NOT_SUPPORTED ? ZPFM_OK
                  : result != ZPFM_OK                       ? result
                                                            : ZPFM_ERR_DATA;
  for (int64_t i = 0; i < ZPFM_BOOKMARK_COUNT; ++i) {
    for (const int64_t row : {ZPF_PLACES_MENU_SET, ZPF_PLACES_MENU_OPEN})
      g_simple_action_set_enabled(
          G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(places_), actionOf(row, i).c_str())),
          ready || placesUnread_ != ZPFM_OK);
    const std::string label = ready ? plain(caption(paths[size_t(i)], true)) : "-";
    if (label == openerLabels_[size_t(i)])
      continue;
    openerLabels_[size_t(i)] = label;
    const std::string name = actionOf(ZPF_PLACES_MENU_OPEN, i);
    GMenuItem *made = g_menu_item_new(label.c_str(), ("places." + name).c_str());
    g_menu_item_set_attribute(made, "zpf-place", "s", name.c_str());
    g_menu_item_set_attribute(made, "zpf-hint", "s", rowKey(ZPF_PLACES_MENU_OPEN, i).c_str());
    if (const std::string accel = rowAccel(ZPF_PLACES_MENU_OPEN, i); !accel.empty())
      g_menu_item_set_attribute(made, "accel", "s", accel.c_str());
    g_menu_remove(openers_, int(i));
    g_menu_insert_item(openers_, int(i), made);
    g_object_unref(made);
  }
}

void ZpfGtkMenuBar::placesFailure(const std::string &text) {
  panel_->setWarning(text);
}

void ZpfGtkMenuBar::openPlace(const std::string &path) {
  // Upstream's empty bookmark opens its virtual root; here Volumes.
  const std::string identity = path.empty() ? std::string(ZPFM_PATH_VOLUMES) : path;
  std::string error;
  int64_t result = ZPFM_OK;
  if (!panel_->openPath(identity, ZPF_NAVIGATION_NEAREST, &error, &result) && result != ZPFM_ERR_ABORTED)
    placesFailure(zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN_SAVED, error.c_str()));
}

void ZpfGtkMenuBar::bookmark(int index, bool keep) {
  refreshPlaces();
  if (index < 0 || index >= int(ZPFM_BOOKMARK_COUNT) ||
      !g_action_group_get_action_enabled(
          G_ACTION_GROUP(places_),
          actionOf(keep ? ZPF_PLACES_MENU_SET : ZPF_PLACES_MENU_OPEN, index).c_str()))
    return;
  // Bookmarks that cannot be read are neither kept nor opened, said with the
  // reason, once for each row or key used.
  if (placesUnread_ != ZPFM_OK) {
    placesFailure(zpfFrontendText(ZPF_FRONTEND_TEXT_FAVOURITES, zpfEngineError(placesUnread_).c_str()));
    return;
  }
  if (keep) {
    if (const int64_t r = panel_->setBookmark(index); r != ZPFM_OK)
      placesFailure(zpfFrontendText(ZPF_FRONTEND_TEXT_SAVE_BOOKMARK, std::to_string(index).c_str(),
                                    zpfEngineError(r).c_str()));
    refreshPlaces();
    return;
  }
  std::vector<std::string> bookmarks;
  if (panel_->places(ZPFM_PLACES_BOOKMARKS, &bookmarks) != ZPFM_OK ||
      bookmarks.size() != size_t(ZPFM_BOOKMARK_COUNT)) {
    placesFailure(zpfTr("Could not read favourites"));
    return;
  }
  openPlace(bookmarks[size_t(index)]);
  refresh();
}

// --------------------------------------------------------- Folders History

void ZpfGtkMenuBar::showHistory() {
  if (!panel_->placesAvailable())
    return;
  History h;
  if (const int64_t r = panel_->places(ZPFM_PLACES_HISTORY, &h.stored); r != ZPFM_OK) {
    placesFailure(zpfFrontendText(ZPF_FRONTEND_TEXT_READ_FOLDER_HISTORY, zpfEngineError(r).c_str()));
    return;
  }
  for (const auto &path : h.stored)
    h.shown.push_back(caption(path, false));
  h.window = gtk_window_new();
  gtk_widget_set_name(h.window, "foldersHistoryDialog");
  zpfSetWindowTitle(GTK_WINDOW(h.window), zpfTr("Folders History"));
  gtk_window_set_modal(GTK_WINDOW(h.window), TRUE);
  gtk_window_set_transient_for(GTK_WINDOW(h.window), window_);
  gtk_window_set_default_size(GTK_WINDOW(h.window), 640, 420);
  GtkWidget *content = margins(gtk_box_new(GTK_ORIENTATION_VERTICAL, 6));
  h.rows = gtk_string_list_new(nullptr);
  for (const auto &text : h.shown)
    gtk_string_list_append(h.rows, text.c_str());
  h.selection = gtk_multi_selection_new(G_LIST_MODEL(h.rows));
  GtkListItemFactory *rowFactory = gtk_signal_list_item_factory_new();
  g_signal_connect(rowFactory, "setup", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *item, gpointer) {
                     zpfBarrier([&] {
                       GtkWidget *label = gtk_label_new(nullptr);
                       gtk_label_set_xalign(GTK_LABEL(label), 0);
                       gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
                       // The row's item, whose position the focus reads.
                       g_object_set_data(G_OBJECT(label), "zpf-item", GTK_LIST_ITEM(item));
                       gtk_list_item_set_child(GTK_LIST_ITEM(item), label);
                     });
                   }),
                   nullptr);
  g_signal_connect(rowFactory, "bind", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *item, gpointer) {
                     zpfBarrier([&] {
                       auto *text = GTK_STRING_OBJECT(gtk_list_item_get_item(GTK_LIST_ITEM(item)));
                       gtk_label_set_text(GTK_LABEL(gtk_list_item_get_child(GTK_LIST_ITEM(item))),
                                          gtk_string_object_get_string(text));
                       zpfNoHoverSelect(gtk_list_item_get_child(GTK_LIST_ITEM(item)));
                     });
                   }),
                   nullptr);
  h.list = gtk_list_view_new(GTK_SELECTION_MODEL(g_object_ref(h.selection)), rowFactory);
  gtk_widget_set_name(h.list, "foldersHistoryList");
  // With the Single-click option one click opens the entry, as upstream's
  // LVS_EX_ONECLICKACTIVATE and as a panel opens its item.
  gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(h.list), panel_->options().single_click != 0);
  if (panel_->options().single_click)
    // The row selected is the one OK opens.
    zpfHoverSelectRows(h.list, {}, [&h](GtkWidget *label) {
      if (auto *item = static_cast<GtkListItem *>(g_object_get_data(G_OBJECT(label), "zpf-item")))
        h.focused = gtk_list_item_get_position(item);
    });
  // As upstream's OnEnter: with Alt held the entry is shown.
  g_signal_connect(h.list, "activate", G_CALLBACK(+[](GtkListView *list, guint at, gpointer data) {
                     zpfBarrier([&] {
                       auto &history = *static_cast<History *>(data);
                       // The row activated is the one OK takes.
                       gtk_selection_model_select_item(GTK_SELECTION_MODEL(history.selection), at, TRUE);
                       history.focused = at;
                       if (altHeld(GTK_WIDGET(list)))
                         history.details();
                       else
                         endWith(history.answer, true);
                     });
                   }),
                   &h);
  GtkEventController *keys = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
  g_signal_connect(keys, "key-pressed",
                   G_CALLBACK(+[](GtkEventControllerKey *, guint keyval, guint, GdkModifierType state,
                                  gpointer data) -> gboolean {
                     return zpfBarrier([&]() -> gboolean {
                       auto &history = *static_cast<History *>(data);
                       const auto mods = state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_ALT_MASK);
                       const bool enter = keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter ||
                                          keyval == GDK_KEY_ISO_Enter;
                       if (keyval == GDK_KEY_Delete || keyval == GDK_KEY_KP_Delete) {
                         history.remove();
                         return TRUE;
                       }
                       if (mods == GDK_CONTROL_MASK &&
                           (keyval == GDK_KEY_c || keyval == GDK_KEY_C || keyval == GDK_KEY_Insert ||
                            keyval == GDK_KEY_KP_Insert)) {
                         history.copy();
                         return TRUE;
                       }
                       // With Alt held, whatever else is, the entry is shown, as
                       // upstream's OnEnter.
                       if (enter && (mods & GDK_ALT_MASK)) {
                         history.details();
                         return TRUE;
                       }
                       if (enter && !mods) {
                         endWith(history.answer, true);
                         return TRUE;
                       }
                       return FALSE;
                     });
                   }),
                   &h);
  gtk_widget_add_controller(h.list, keys);
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_widget_set_name(scroll, "historyArea");
  gtk_widget_set_vexpand(scroll, TRUE);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), h.list);
  GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_halign(buttons, GTK_ALIGN_END);
  GtkWidget *ok = gtk_button_new_with_label(zpfTr("OK").c_str());
  gtk_widget_set_name(ok, "ok");
  GtkWidget *cancel = gtk_button_new_with_mnemonic(mnemonic(zpfTr("&Cancel")).c_str());
  gtk_widget_set_name(cancel, "cancel");
  gtk_box_append(GTK_BOX(buttons), ok);
  gtk_box_append(GTK_BOX(buttons), cancel);
  gtk_box_append(GTK_BOX(content), scroll);
  gtk_box_append(GTK_BOX(content), buttons);
  gtk_window_set_child(GTK_WINDOW(h.window), content);
  h.answer.loop = g_main_loop_new(nullptr, FALSE);
  cancelling(h.window, h.answer);
  g_signal_connect(ok, "clicked", G_CALLBACK(+[](GtkButton *, gpointer data) {
                     zpfBarrier([&] { endWith(*static_cast<Answer *>(data), true); });
                   }),
                   &h.answer);
  g_signal_connect(cancel, "clicked", G_CALLBACK(+[](GtkButton *, gpointer data) {
                     zpfBarrier([&] { endWith(*static_cast<Answer *>(data), false); });
                   }),
                   &h.answer);
  // ponytail: GTK 4.14 gives no focused position, so the row the focus
  // moves to is kept as it moves; a later GTK's getter would replace it.
  g_signal_connect(
      h.window, "notify::focus-widget", G_CALLBACK(+[](GObject *window, GParamSpec *, gpointer data) {
        zpfBarrier([&] {
          auto &history = *static_cast<History *>(data);
          GtkWidget *row = gtk_root_get_focus(GTK_ROOT(window));
          GtkWidget *label =
              row && gtk_widget_get_parent(row) == history.list ? gtk_widget_get_first_child(row) : nullptr;
          auto *rowItem =
              label ? static_cast<GtkListItem *>(g_object_get_data(G_OBJECT(label), "zpf-item")) : nullptr;
          if (const guint at = rowItem ? gtk_list_item_get_position(rowItem) : GTK_INVALID_LIST_POSITION;
              at != GTK_INVALID_LIST_POSITION)
            history.focused = at;
        });
      }),
      &h);
  if (!h.stored.empty()) {
    h.focused = 0;
    gtk_list_view_scroll_to(GTK_LIST_VIEW(h.list), 0,
                            GtkListScrollFlags(GTK_LIST_SCROLL_FOCUS | GTK_LIST_SCROLL_SELECT), nullptr);
  }
  gtk_widget_grab_focus(h.list);
  // OK keeps the rows left (zpfm_history_replace) in the history kept, which
  // Exit saves, as upstream's, then opens the row focused; a history that
  // cannot be kept (out of memory) is said and the window stays.
  std::string open;
  bool opening = false;
  while (waitFor(GTK_WINDOW(h.window), h.answer)) {
    if (h.changed)
      if (const int64_t r = panel_->replaceHistory(h.stored); r != ZPFM_OK) {
        zpfBox(GTK_WINDOW(h.window), zpfTr("Folders History"), zpfEngineError(r));
        continue;
      }
    if (const int64_t row = h.focused; row >= 0 && size_t(row) < h.stored.size()) {
      open = h.stored[size_t(row)];
      opening = true;
    }
    break;
  }
  gtk_window_destroy(GTK_WINDOW(h.window));
  g_main_loop_unref(h.answer.loop);
  g_object_unref(h.selection);
  if (opening)
    openPlace(open);
}
