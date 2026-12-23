// Properties, as Qt's properties_dialog.cpp and its menu bar's
// IDM_PROPERTIES: upstream's ListViewDialog and EditDialog.
#include "properties_dialog.h"

#include "../../abi/text/zpfm_text.h"
#include "localisation.h"
#include "menu_bar.h"
#include "message.h"
#include "panel.h"
#include "progress_window.h"

#include <new>

namespace {
// The window's state while it shows: the rows, the selection, the window.
struct Shown {
  const ZpfPropertyRows &rows;
  GtkSelectionModel *selection = nullptr;
  GtkWidget *window = nullptr;
  bool singleClick = false;
  // Single-click: the list's presses, the last a double click's second.
  ZpfGtkClicks clicks{};
  bool second = false;
};

// A value as upstream's list shows it (zpf_property_display_text); one the
// core cannot make shows as it is, but for want of memory: that throws
// std::bad_alloc, or with result is put there (left as it was otherwise).
std::string displayed(const std::string &value, int64_t *result = nullptr) {
  int64_t made = ZPFM_OK;
  std::string shown = zpfSizedString(
      [&](char *out, int64_t capacity) { return zpf_property_display_text(value.c_str(), out, capacity); },
      &made);
  if (made == ZPFM_ERR_NO_MEM) {
    if (!result)
      throw std::bad_alloc();
    *result = made;
  }
  return made == ZPFM_OK ? shown : value;
}

// The selected rows, in order.
std::vector<guint> selectedRows(GtkSelectionModel *rows) {
  std::vector<guint> out;
  GtkBitset *set = gtk_selection_model_get_selection(rows);
  GtkBitsetIter at;
  guint position = 0;
  for (bool more = gtk_bitset_iter_init_first(&at, set, &position); more;
       more = gtk_bitset_iter_next(&at, &position))
    out.push_back(position);
  gtk_bitset_unref(set);
  return out;
}

// Upstream's EditDialog: the one selected row's value whole, read-only,
// unwrapped with scroll bars, and only Close.
void showValue(Shown &s) {
  const auto selected = selectedRows(s.selection);
  if (selected.size() != 1)
    return;
  const auto &row = s.rows[selected[0]];
  GtkWidget *window = gtk_window_new();
  gtk_widget_set_name(window, "propertyValueDialog");
  zpfSetWindowTitle(GTK_WINDOW(window), row.first);
  gtk_window_set_default_size(GTK_WINDOW(window), 640, 400);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *text = gtk_text_view_new();
  gtk_widget_set_name(text, "propertyValue");
  gtk_text_view_set_editable(GTK_TEXT_VIEW(text), FALSE);
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text), GTK_WRAP_NONE);
  gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(text)), row.second.c_str(),
                           int(row.second.size()));
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), text);
  gtk_widget_set_vexpand(scroll, TRUE);
  gtk_box_append(GTK_BOX(content), scroll);
  GtkWidget *close = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Close")).c_str());
  gtk_widget_set_name(close, "close");
  gtk_widget_set_halign(close, GTK_ALIGN_END);
  gtk_box_append(GTK_BOX(content), close);
  gtk_window_set_child(GTK_WINDOW(window), content);
  gtk_window_set_default_widget(GTK_WINDOW(window), close);
  zpfEscapeCloses(GTK_WINDOW(window));
  ZpfGtkModal modal(0);
  modal.answers(close, 0);
  modal.run(GTK_WINDOW(window), GTK_WINDOW(s.window));
  gtk_window_destroy(GTK_WINDOW(window));
}

// Ctrl+C and Ctrl+Insert: the selected rows in the core's words, the values
// whole; text that cannot be made (out of memory) is said, not left
// uncopied in silence.
gboolean copied(GtkWidget *, GVariant *, gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto &s = *static_cast<Shown *>(data);
    std::vector<std::string> rows;
    for (const guint row : selectedRows(s.selection)) {
      rows.push_back(s.rows[row].first);
      rows.push_back(s.rows[row].second);
    }
    int64_t result = ZPFM_OK;
    const std::string text = zpfRowsText(ZPF_ROWS_COPY, rows, &result);
    if (result != ZPFM_OK)
      zpfBox(GTK_WINDOW(s.window), zpfTr("Properties"), zpfEngineError(result));
    else
      gdk_clipboard_set_text(gtk_widget_get_clipboard(s.window), text.c_str());
    return TRUE;
  });
}

// Enter: the one selected row's value, the selection as it is, as upstream's
// OnEnter and Qt's event filter (not the list's "activate", a click's).
gboolean entered(GtkWidget *, GVariant *, gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    showValue(*static_cast<Shown *>(data));
    return TRUE;
  });
}

// A name's cell (data NULL) or a value's (data the values). A value is data
// (zpfDataLabel), cut at its end rather than widening the list past the
// window: right to left, the list then showed its far end, the names cut off.
void cellSetup(GtkSignalListItemFactory *, GObject *object, gpointer data) {
  zpfBarrier([&] {
    GtkWidget *cell = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(cell), 0);
    if (data) {
      zpfDataLabel(GTK_LABEL(cell), 0);
      gtk_label_set_ellipsize(GTK_LABEL(cell), PANGO_ELLIPSIZE_END);
    }
    gtk_list_item_set_child(GTK_LIST_ITEM(object), cell);
  });
}
// A row's name (data NULL) or its value as shown (data the values), by its
// position.
void cellBind(GtkSignalListItemFactory *, GObject *object, gpointer data) {
  zpfBarrier([&] {
    auto *listItem = GTK_LIST_ITEM(object);
    const char *text =
        data ? gtk_string_list_get_string(GTK_STRING_LIST(data), gtk_list_item_get_position(listItem))
             : gtk_string_object_get_string(GTK_STRING_OBJECT(gtk_list_item_get_item(listItem)));
    gtk_label_set_text(GTK_LABEL(gtk_list_item_get_child(listItem)), text ? text : "");
    zpfNoHoverSelect(gtk_list_item_get_child(listItem));
  });
}
GtkListItemFactory *propertyCells(GtkStringList *values) {
  GtkListItemFactory *made = gtk_signal_list_item_factory_new();
  g_signal_connect(made, "setup", G_CALLBACK(cellSetup), values);
  g_signal_connect(made, "bind", G_CALLBACK(cellBind), values);
  return made;
}
} // namespace

void zpfShowProperties(GtkWindow *parent, const ZpfPropertyRows &rows, bool singleClick,
                       const std::vector<std::string> *shown) {
  Shown s{rows};
  s.singleClick = singleClick;
  // The names are the list's rows; each value as shown is beside them, the
  // list's ("zpf-values"), where the tests and the adapter read it.
  GtkStringList *names = gtk_string_list_new(nullptr), *values = gtk_string_list_new(nullptr);
  for (size_t i = 0; i < rows.size(); ++i) {
    gtk_string_list_append(names, rows[i].first.c_str());
    gtk_string_list_append(values,
                           (shown && i < shown->size() ? (*shown)[i] : displayed(rows[i].second)).c_str());
  }
  s.selection = GTK_SELECTION_MODEL(gtk_multi_selection_new(G_LIST_MODEL(names)));
  s.window = gtk_window_new();
  gtk_widget_set_name(s.window, "propertiesDialog");
  zpfSetWindowTitle(GTK_WINDOW(s.window), zpfTr("Properties"));
  gtk_window_set_default_size(GTK_WINDOW(s.window), 740, 520);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *list = gtk_column_view_new(GTK_SELECTION_MODEL(g_object_ref(s.selection)));
  gtk_widget_set_name(list, "propertiesList");
  g_object_set_data_full(G_OBJECT(list), "zpf-values", values, g_object_unref);
  gtk_column_view_set_reorderable(GTK_COLUMN_VIEW(list), FALSE);
  // Two blank headers, not sorting; the value takes the room left.
  for (GtkStringList *shown : {static_cast<GtkStringList *>(nullptr), values}) {
    GtkColumnViewColumn *column = gtk_column_view_column_new("", propertyCells(shown));
    gtk_column_view_column_set_resizable(column, TRUE);
    gtk_column_view_column_set_expand(column, shown != nullptr);
    gtk_column_view_append_column(GTK_COLUMN_VIEW(list), column);
    g_object_unref(column);
  }
  // With the Single-click option one click activates, as upstream's
  // LVS_EX_ONECLICKACTIVATE (GTK's selects nothing as it activates: the
  // row clicked is selected here).
  gtk_column_view_set_single_click_activate(GTK_COLUMN_VIEW(list), singleClick);
  // A double click, or with Single-click one click (the list's "activate";
  // Enter is the keys' below): the value whole, as a panel opens its item;
  // with Single-click a click with Ctrl or Shift held only selects, and a
  // double click's second click does nothing, told by the presses
  // themselves, seen here before the rows see them (ZpfGtkClicks).
  if (singleClick) {
    zpfHoverSelectRows(list);
    GtkGesture *presses = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(presses), GDK_BUTTON_PRIMARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(presses), GTK_PHASE_CAPTURE);
    g_signal_connect(presses, "pressed",
                     G_CALLBACK(+[](GtkGestureClick *gesture, int, double x, double y, gpointer data) {
                       zpfBarrier([&] {
                         auto &shown = *static_cast<Shown *>(data);
                         shown.second = shown.clicks.secondPress(gesture, x, y);
                       });
                     }),
                     &s);
    gtk_widget_add_controller(list, GTK_EVENT_CONTROLLER(presses));
  }
  g_signal_connect(list, "activate", G_CALLBACK(+[](GtkColumnView *view, guint row, gpointer data) {
                     zpfBarrier([&] {
                       auto &shown = *static_cast<Shown *>(data);
                       if (shown.singleClick) {
                         GdkSeat *seat =
                             gdk_display_get_default_seat(gtk_widget_get_display(GTK_WIDGET(view)));
                         GdkDevice *keyboard = seat ? gdk_seat_get_keyboard(seat) : nullptr;
                         const bool held = keyboard && (gdk_device_get_modifier_state(keyboard) &
                                                        (GDK_SHIFT_MASK | GDK_CONTROL_MASK));
                         if (held || shown.second)
                           return;
                         gtk_selection_model_select_item(shown.selection, row, TRUE);
                       }
                       showValue(shown);
                     });
                   }),
                   &s);
  // As upstream's list (ListViewDialog.cpp): Ctrl+C or Ctrl+Insert copies the
  // selected rows, each "name: value" and a line break; Enter shows the one
  // selected row's value, before a row takes it for its activation.
  GtkEventController *keys = gtk_shortcut_controller_new();
  gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
  gtk_widget_add_controller(list, keys);
  for (const guint keyval : {GDK_KEY_c, GDK_KEY_Insert})
    gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys),
                                         gtk_shortcut_new(gtk_keyval_trigger_new(keyval, GDK_CONTROL_MASK),
                                                          gtk_callback_action_new(copied, &s, nullptr)));
  for (const guint keyval : {GDK_KEY_Return, GDK_KEY_KP_Enter, GDK_KEY_ISO_Enter})
    gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys),
                                         gtk_shortcut_new(gtk_keyval_trigger_new(keyval, GdkModifierType(0)),
                                                          gtk_callback_action_new(entered, &s, nullptr)));
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_widget_set_name(scroll, "propertiesArea");
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
  gtk_widget_set_vexpand(scroll, TRUE);
  gtk_box_append(GTK_BOX(content), scroll);
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_halign(row, GTK_ALIGN_END);
  GtkWidget *ok = gtk_button_new_with_label(zpfTr("OK").c_str());
  gtk_widget_set_name(ok, "ok");
  GtkWidget *cancel = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Cancel")).c_str());
  gtk_widget_set_name(cancel, "cancel");
  gtk_box_append(GTK_BOX(row), ok);
  gtk_box_append(GTK_BOX(row), cancel);
  gtk_box_append(GTK_BOX(content), row);
  gtk_window_set_child(GTK_WINDOW(s.window), content);
  gtk_window_set_default_widget(GTK_WINDOW(s.window), ok);
  zpfEscapeCloses(GTK_WINDOW(s.window));
  // The upstream default is SelectFirst=false: the list has the focus and
  // nothing is selected.
  gtk_widget_grab_focus(list);
  ZpfGtkModal modal(1);
  modal.answers(ok, 0);
  modal.answers(cancel, 1);
  modal.run(GTK_WINDOW(s.window), parent);
  gtk_window_destroy(GTK_WINDOW(s.window));
  g_object_unref(s.selection);
}

void zpfProperties(const ZpfEngineLink *link, ZpfGtkPanel *panel, GtkWindow *parent) {
  ZpfmProperties *snapshot = nullptr;
  std::string scratch;
  int64_t result = panel->folder()
                       ? zpf_properties_open_text(panel->folder(), zpfTextLookup, &scratch, &snapshot)
                       : ZPFM_ERR_NOT_SUPPORTED;
  ZpfPropertyRows rows;
  if (result == ZPFM_OK) {
    const int64_t count = ZPF_CALL(link, properties_count)(snapshot);
    if (count < 0)
      result = count;
    for (int64_t i = 0; result == ZPFM_OK && i < count; ++i) {
      ZpfmPropertyRow row{};
      result = ZPF_CALL(link, properties_get)(snapshot, i, &row);
      if (result == ZPFM_OK)
        rows.emplace_back(row.name ? row.name : "", row.value ? row.value : "");
    }
  }
  ZPF_CALL(link, properties_close)(snapshot);
  // Each value as the window shows it, made before the window: the core
  // out of memory for one is said as a row that cannot be read is.
  std::vector<std::string> shown;
  for (size_t i = 0; result == ZPFM_OK && i < rows.size(); ++i)
    shown.push_back(displayed(rows[i].second, &result));
  if (result != ZPFM_OK) {
    zpfBox(parent, zpfTr("Properties"),
           zpfArg(zpfTr("Cannot read properties: %1"), {zpfEngineError(result)}));
    return;
  }
  zpfShowProperties(parent, rows, panel->options().single_click != 0, &shown);
}
