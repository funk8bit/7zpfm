// Delete Temporary Files' list over the scratch store, as Qt's
// ZpfTempDirDialog and zpfCacheDialog (scratch_store.cpp).
#include "temp_files.h"

#include "compress_dialog.h"
#include "localisation.h"
#include "menu_bar.h"
#include "message.h"

#include <cstring>
#include <memory>

namespace {

// A column's cells: which column, of which list.
struct Column {
  ZpfGtkTempFiles *list;
  int64_t id;
  static void drop(gpointer data, GClosure *) {
    zpfBarrier([&] { delete static_cast<Column *>(data); });
  }
};

// What a button or a menu entry does to the list.
struct Act {
  using Do = void (*)(ZpfGtkTempFiles &);
  ZpfGtkTempFiles *list;
  Do act;
  static void drop(gpointer data, GClosure *) {
    zpfBarrier([&] { delete static_cast<Act *>(data); });
  }
};

// A label as a menu shows it: no mnemonic, a literal '_' doubled.
std::string plain(const std::string &label) {
  std::string out;
  for (const char c : label)
    if (c == '_')
      out += "__";
    else if (c != '&')
      out += c;
  return out;
}

// The modifiers held on the window's keyboard now (a double click's, a
// click's), as Qt's keyboardModifiers.
GdkModifierType heldModifiers(GtkWidget *widget) {
  GdkSeat *seat = gdk_display_get_default_seat(gtk_widget_get_display(widget));
  GdkDevice *keyboard = seat ? gdk_seat_get_keyboard(seat) : nullptr;
  return GdkModifierType(keyboard ? gdk_device_get_modifier_state(keyboard) &
                                        (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_ALT_MASK)
                                  : 0);
}

// The cell a label of the list shows, through its widget's data.
GtkColumnViewCell *cellOf(GtkWidget *label) {
  return static_cast<GtkColumnViewCell *>(g_object_get_data(G_OBJECT(label), "zpf-cell"));
}

// The first of the list's labels under widget, widget included, or NULL.
GtkWidget *labelUnder(GtkWidget *widget) {
  if (cellOf(widget))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
       child = gtk_widget_get_next_sibling(child))
    if (GtkWidget *found = labelUnder(child))
      return found;
  return nullptr;
}

} // namespace

ZpfGtkTempFiles::ZpfGtkTempFiles(const std::string &root, const ZpfPanelOptions &options,
                                 OpenOutside openOutside, InPanel inPanel, GtkWindow *parent)
    : root_(root), openOutside_(std::move(openOutside)), inPanel_(std::move(inPanel)), parent_(parent) {
  flags_ = (options.show_dots ? ZPF_SCRATCH_LIST_DOTS : 0) | (options.time_utc ? ZPF_SCRATCH_LIST_UTC : 0);
  fullRow_ = options.full_row != 0;
  singleClick_ = options.single_click != 0;
  window_ = gtk_window_new();
  gtk_widget_set_name(window_, "tempDirDialog");
  g_object_set_data(G_OBJECT(window_), "zpf-temp-files", this);
  zpfSetWindowTitle(window(), words(ZPF_SCRATCH_TEXT_TITLE));
  gtk_window_set_default_size(window(), 820, 520);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  const auto button = [](const std::string &label, const char *name) {
    GtkWidget *made = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(label).c_str());
    gtk_widget_set_name(made, name);
    return made;
  };
  GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *remove = button(words(ZPF_SCRATCH_TEXT_DELETE), "delete");
  GtkWidget *reread = button(zpfTr("&Refresh"), "refresh");
  gtk_box_append(GTK_BOX(top), remove);
  gtk_box_append(GTK_BOX(top), reread);
  gtk_box_append(GTK_BOX(content), top);
  GtkWidget *path = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  parentButton_ = gtk_button_new_with_label("<--");
  gtk_widget_set_name(parentButton_, "parent");
  folder_ = gtk_entry_new();
  gtk_widget_set_name(folder_, "folder");
  gtk_editable_set_editable(GTK_EDITABLE(folder_), FALSE);
  gtk_widget_set_hexpand(folder_, TRUE);
  gtk_box_append(GTK_BOX(path), parentButton_);
  gtk_box_append(GTK_BOX(path), folder_);
  gtk_box_append(GTK_BOX(content), path);
  // The rows are the core's list's, by position: the model holds one
  // string per row, and each cell reads its text from the list.
  model_ = gtk_string_list_new(nullptr);
  selection_ = GTK_SELECTION_MODEL(gtk_multi_selection_new(G_LIST_MODEL(model_)));
  view_ = gtk_column_view_new(GTK_SELECTION_MODEL(g_object_ref(selection_)));
  gtk_widget_set_name(view_, "list");
  gtk_column_view_set_show_row_separators(view(), options.show_grid != 0);
  gtk_column_view_set_show_column_separators(view(), options.show_grid != 0);
  // Without Full row select only the Name cell shows the selection, as
  // upstream's list and the panels' (the panels' style).
  if (!fullRow_)
    gtk_widget_add_css_class(view_, "zpf-name-select");
  gtk_column_view_set_single_click_activate(view(), singleClick_);
  for (int64_t c = 0; c < ZPF_SCRATCH_COLUMNS; ++c) {
    GtkListItemFactory *cells = gtk_signal_list_item_factory_new();
    g_signal_connect_data(
        cells, "setup", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *object, gpointer data) {
          zpfBarrier([&] {
            auto *cell = GTK_COLUMN_VIEW_CELL(object);
            const auto &column = *static_cast<Column *>(data);
            ZpfGtkTempFiles &self = *column.list;
            GtkWidget *label = gtk_label_new(nullptr);
            gtk_widget_set_name(label, ("cell" + std::to_string(column.id)).c_str());
            const bool number = column.id == ZPF_SCRATCH_COL_SIZE || column.id == ZPF_SCRATCH_COL_FILES ||
                                column.id == ZPF_SCRATCH_COL_FOLDERS;
            gtk_label_set_xalign(GTK_LABEL(label), number ? 1 : 0);
            gtk_widget_set_hexpand(label, TRUE);
            if (column.id == ZPF_SCRATCH_COL_NAME)
              gtk_widget_add_css_class(label, "zpf-name");
            g_object_set_data(G_OBJECT(label), "zpf-cell", cell);
            // A right click: the menu of its row, which it selects, as a
            // click does, unless it is selected already.
            GtkGesture *menu = gtk_gesture_click_new();
            gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(menu), GDK_BUTTON_SECONDARY);
            g_signal_connect(
                menu, "pressed",
                G_CALLBACK(+[](GtkGestureClick *gesture, int, double x, double y, gpointer data) {
                  zpfBarrier([&] {
                    auto &column = *static_cast<Column *>(data);
                    ZpfGtkTempFiles &self = *column.list;
                    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
                    GtkWidget *label = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
                    const guint row = gtk_column_view_cell_get_position(cellOf(label));
                    if (!self.fullRow_ && column.id != ZPF_SCRATCH_COL_NAME) {
                      gtk_selection_model_unselect_all(self.selection_);
                    } else if (row != GTK_INVALID_LIST_POSITION) {
                      if (!gtk_selection_model_is_selected(self.selection_, row))
                        gtk_selection_model_select_item(self.selection_, row, TRUE);
                      self.focusOn(row);
                    }
                    graphene_point_t at = GRAPHENE_POINT_INIT(float(x), float(y)), in{};
                    if (!gtk_widget_compute_point(label, self.view_, &at, &in))
                      in = at;
                    self.contextMenu(in.x, in.y, false);
                  });
                }),
                data);
            gtk_widget_add_controller(label, GTK_EVENT_CONTROLLER(menu));
            // Without Full row select a click outside Name is on the list's
            // empty space: it selects nothing, and opens nothing.
            if (column.id != ZPF_SCRATCH_COL_NAME && !self.fullRow_) {
              GtkGesture *empty = gtk_gesture_click_new();
              gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(empty), GDK_BUTTON_PRIMARY);
              g_signal_connect(empty, "pressed",
                               G_CALLBACK(+[](GtkGestureClick *gesture, int, double, double, gpointer data) {
                                 zpfBarrier([&] {
                                   gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
                                   gtk_selection_model_unselect_all(
                                       static_cast<Column *>(data)->list->selection_);
                                 });
                               }),
                               data);
              gtk_widget_add_controller(label, GTK_EVENT_CONTROLLER(empty));
            }
            gtk_column_view_cell_set_child(cell, label);
          });
        }),
        new Column{this, c}, Column::drop, GConnectFlags(0));
    g_signal_connect_data(
        cells, "bind", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *object, gpointer data) {
          zpfBarrier([&] {
            auto *cell = GTK_COLUMN_VIEW_CELL(object);
            const auto &column = *static_cast<Column *>(data);
            gtk_label_set_text(
                GTK_LABEL(gtk_column_view_cell_get_child(cell)),
                column.list->cellText(gtk_column_view_cell_get_position(cell), column.id).c_str());
            zpfNoHoverSelect(gtk_column_view_cell_get_child(cell));
          });
        }),
        new Column{this, c}, Column::drop, GConnectFlags(0));
    GtkColumnViewColumn *column =
        gtk_column_view_column_new(zpfCoreText(zpf_scratch_list_header, c).c_str(), cells);
    gtk_column_view_column_set_resizable(column, TRUE);
    // A header's click sorts, as the core says (showSort keeps its arrow).
    GtkSorter *sorter = GTK_SORTER(gtk_custom_sorter_new(nullptr, nullptr, nullptr));
    gtk_column_view_column_set_sorter(column, sorter);
    g_object_unref(sorter);
    gtk_column_view_append_column(view(), column);
    columns_.push_back(column);
    g_object_unref(column);
  }
  g_signal_connect(gtk_column_view_get_sorter(view()), "changed",
                   G_CALLBACK(+[](GtkSorter *sorter, GtkSorterChange, gpointer data) {
                     zpfBarrier([&] {
                       auto &self = *static_cast<ZpfGtkTempFiles *>(data);
                       if (self.sorting_)
                         return;
                       GtkColumnViewColumn *clicked =
                           gtk_column_view_sorter_get_primary_sort_column(GTK_COLUMN_VIEW_SORTER(sorter));
                       for (size_t c = 0; c < self.columns_.size(); ++c)
                         if (self.columns_[c] == clicked)
                           return self.sort(int64_t(c));
                       self.showSort();
                     });
                   }),
                   this);
  // A double click, or with Single-click one click, opens its row, as Enter
  // does (the keys', keyPressed); Single-click's second click of a double
  // click does nothing, the first having opened the row. The second is told
  // by the presses themselves, seen here before the rows see them
  // (ZpfGtkClicks), not by the time since a row last opened: clicks on two
  // rows each open, and a second click handled after a slow listing opens
  // nothing of what is then listed under it.
  if (singleClick_) {
    // Without Full row select only the Name cell takes its row.
    zpfHoverSelectRows(view_, [this](GtkWidget *cell) {
      return fullRow_ || gtk_widget_has_css_class(cell, "zpf-name");
    });
    GtkGesture *presses = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(presses), GDK_BUTTON_PRIMARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(presses), GTK_PHASE_CAPTURE);
    g_signal_connect(presses, "pressed",
                     G_CALLBACK(+[](GtkGestureClick *gesture, int, double x, double y, gpointer data) {
                       zpfBarrier([&] {
                         auto &self = *static_cast<ZpfGtkTempFiles *>(data);
                         self.secondClick_ = self.clicks_.secondPress(gesture, x, y);
                       });
                     }),
                     this);
    gtk_widget_add_controller(view_, GTK_EVENT_CONTROLLER(presses));
  }
  g_signal_connect(view_, "activate", G_CALLBACK(+[](GtkColumnView *view, guint row, gpointer data) {
                     zpfBarrier([&] {
                       auto &self = *static_cast<ZpfGtkTempFiles *>(data);
                       if (self.singleClick_ && self.secondClick_)
                         return;
                       gtk_selection_model_select_item(self.selection_, row, TRUE);
                       self.focusOn(row);
                       self.openSelected(heldModifiers(GTK_WIDGET(view)));
                     });
                   }),
                   this);
  GtkEventController *keys = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
  g_signal_connect(keys, "key-pressed", G_CALLBACK(keyPressed), this);
  gtk_widget_add_controller(view_, keys);
  // A right click on the list's empty space: the menu of no row.
  GtkGesture *empty = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(empty), GDK_BUTTON_SECONDARY);
  g_signal_connect(empty, "pressed",
                   G_CALLBACK(+[](GtkGestureClick *gesture, int, double x, double y, gpointer data) {
                     zpfBarrier([&] {
                       auto &self = *static_cast<ZpfGtkTempFiles *>(data);
                       gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
                       gtk_selection_model_unselect_all(self.selection_);
                       self.contextMenu(x, y, false);
                     });
                   }),
                   this);
  gtk_widget_add_controller(view_, GTK_EVENT_CONTROLLER(empty));
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_widget_set_name(scroll, "tempFilesArea");
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view_);
  gtk_widget_set_vexpand(scroll, TRUE);
  gtk_box_append(GTK_BOX(content), scroll);
  const std::string filter = words(ZPF_SCRATCH_TEXT_FILTER);
  const char *filters[] = {filter.c_str(), nullptr};
  GtkWidget *shown = gtk_drop_down_new_from_strings(filters);
  gtk_widget_set_name(shown, "filter");
  gtk_widget_set_sensitive(shown, FALSE);
  gtk_box_append(GTK_BOX(content), shown);
  GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_halign(bottom, GTK_ALIGN_END);
  GtkWidget *help = button(zpfTr("&Help"), "help");
  closeButton_ = button(zpfTr("Close"), "close");
  gtk_box_append(GTK_BOX(bottom), help);
  gtk_box_append(GTK_BOX(bottom), closeButton_);
  gtk_box_append(GTK_BOX(content), bottom);
  gtk_window_set_child(window(), content);
  zpfEscapeCloses(window());
  // As upstream's: no default button; a button gives the focus back to the
  // list.
  const auto clicked = [&](GtkWidget *pressed, Act::Do act) {
    g_signal_connect_data(pressed, "clicked", G_CALLBACK(+[](GtkButton *, gpointer data) {
                            zpfBarrier([&] {
                              const auto &act = *static_cast<Act *>(data);
                              act.act(*act.list);
                              gtk_widget_grab_focus(act.list->view_);
                            });
                          }),
                          new Act{this, act}, Act::drop, GConnectFlags(0));
  };
  clicked(remove, [](ZpfGtkTempFiles &self) { self.deleteSelected(); });
  clicked(reread, [](ZpfGtkTempFiles &self) { self.refresh(); });
  clicked(parentButton_, [](ZpfGtkTempFiles &self) { self.goUp(); });
  // As upstream's Help: the topic, built in, over the list, which stays open.
  clicked(help, [](ZpfGtkTempFiles &self) { zpfShowHelp(self.window(), ZPF_HELP_TEMP); });
  // The context menu, its entries' actions on the list.
  menu_ = g_menu_new();
  actions_ = g_simple_action_group_new();
  const auto action = [&](const char *name, Act::Do act) {
    GSimpleAction *made = g_simple_action_new(name, nullptr);
    g_signal_connect_data(made, "activate", G_CALLBACK(+[](GSimpleAction *, GVariant *, gpointer data) {
                            zpfBarrier([&] {
                              const auto &act = *static_cast<Act *>(data);
                              act.act(*act.list);
                            });
                          }),
                          new Act{this, act}, Act::drop, GConnectFlags(0));
    g_action_map_add_action(G_ACTION_MAP(actions_), G_ACTION(made));
    g_object_unref(made);
  };
  action("delete", [](ZpfGtkTempFiles &self) { self.deleteSelected(); });
  action("outside", [](ZpfGtkTempFiles &self) { self.openOutside(); });
  action("panel", [](ZpfGtkTempFiles &self) { self.openInPanel(); });
  // Properties of a link is refused, as its other commands.
  action("properties", [](ZpfGtkTempFiles &self) {
    if (!self.refusedLink(self.operated()))
      self.showProperties();
  });
  gtk_widget_insert_action_group(window_, "list", G_ACTION_GROUP(actions_));
  popover_ = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu_));
  gtk_widget_set_name(popover_, "listMenu");
  gtk_popover_set_has_arrow(GTK_POPOVER(popover_), FALSE);
  gtk_widget_set_halign(popover_, GTK_ALIGN_START);
  gtk_widget_set_parent(popover_, content);
  // A popover that held the keyboard focus leaves it nowhere as it closes:
  // it goes back to the list, as the panels' menu gives it back.
  g_signal_connect(popover_, "closed", G_CALLBACK(+[](GtkPopover *, gpointer data) {
                     zpfBarrier([&] {
                       auto &self = *static_cast<ZpfGtkTempFiles *>(data);
                       GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(self.window_));
                       if (!focus || focus == self.popover_ || gtk_widget_is_ancestor(focus, self.popover_))
                         gtk_widget_grab_focus(self.view_);
                     });
                   }),
                   this);
  // GTK 4.14 gives no focused position: the row the focus moves to is kept
  // as it moves, as Folders History keeps it.
  g_signal_connect(window_, "notify::focus-widget", G_CALLBACK(focusMoved), this);
  showSort();
  // The list has the focus, its keys working at once.
  gtk_widget_grab_focus(view_);
}

ZpfGtkTempFiles::~ZpfGtkTempFiles() {
  // The view clears its sort as it goes: nothing sorts again.
  g_signal_handlers_disconnect_by_data(gtk_column_view_get_sorter(view()), this);
  g_signal_handlers_disconnect_by_data(window_, this);
  g_signal_handlers_disconnect_by_data(popover_, this);
  gtk_widget_unparent(popover_);
  gtk_window_destroy(window());
  g_object_unref(selection_);
  g_object_unref(menu_);
  g_object_unref(actions_);
  zpf_scratch_list_close(list_);
}

ZpfGtkTempFiles *ZpfGtkTempFiles::of(GtkWindow *window) {
  return static_cast<ZpfGtkTempFiles *>(g_object_get_data(G_OBJECT(window), "zpf-temp-files"));
}

std::string ZpfGtkTempFiles::words(int64_t what) const {
  return zpfCoreText(zpf_scratch_list_text, static_cast<const ZpfScratchList *>(list_), what);
}

// The core's failure, or the result's own words when it gave none (out of
// memory).
std::string ZpfGtkTempFiles::failed(int64_t result) const {
  const std::string said = words(ZPF_SCRATCH_TEXT_FAILURE);
  return said.empty() ? zpfEngineError(result) : said;
}

std::string ZpfGtkTempFiles::relative() const {
  return list_ ? words(ZPF_SCRATCH_TEXT_RELATIVE) : std::string();
}

guint ZpfGtkTempFiles::rows() const {
  return list_ ? guint(zpf_scratch_list_count(list_)) : 0;
}

std::string ZpfGtkTempFiles::cellText(guint row, int64_t column) const {
  if (!list_ || row >= rows())
    return {};
  return zpfCoreText(zpf_scratch_list_cell, static_cast<const ZpfScratchList *>(list_), int64_t(row), column);
}

// A box over the list, or over its window while the list is not shown.
void ZpfGtkTempFiles::say(const std::string &message) {
  zpfBox(gtk_widget_get_visible(window_) ? window() : parent_, words(ZPF_SCRATCH_TEXT_TITLE), message);
}

bool ZpfGtkTempFiles::reload(const std::string &relative, const std::vector<std::string> &select,
                             const std::string &focus) {
  const std::string base = root_.substr(0, root_.rfind('/')), leaf = root_.substr(root_.rfind('/') + 1);
  std::string scratch;
  std::vector<char> message(65536, '\0');
  ZpfScratchList *next = nullptr;
  const int64_t r =
      zpf_scratch_list_open(base.c_str(), leaf.c_str(), relative.c_str(), column_, descending_ ? 1 : 0,
                            flags_, &next, zpfTextLookup, &scratch, message.data(), int64_t(message.size()));
  if (r != ZPFM_OK) {
    say(message[0] ? std::string(message.data()) : zpfEngineError(r));
    return false;
  }
  // The rows selected and the one focused (zpf_scratch_list_focus).
  std::vector<const char *> names;
  for (const auto &name : select)
    names.push_back(name.c_str());
  std::vector<int64_t> picked(size_t(zpf_scratch_list_count(next)));
  int64_t focusedRow = -1;
  const int64_t selected =
      zpf_scratch_list_focus(next, names.data(), int64_t(names.size()),
                             focus.empty() ? nullptr : focus.c_str(), picked.data(), &focusedRow);
  if (selected < 0) {
    zpf_scratch_list_close(next);
    say(zpfEngineError(selected));
    return false;
  }
  zpf_scratch_list_close(list_);
  list_ = next;
  // Every row read again from the new list; the focus stays in the list.
  const auto inList = [this] {
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(window_));
    return focus && (focus == view_ || gtk_widget_is_ancestor(focus, view_));
  };
  const bool had = inList();
  const guint count = rows();
  std::vector<const char *> fresh(count, "");
  fresh.push_back(nullptr);
  gtk_string_list_splice(model_, 0, g_list_model_get_n_items(G_LIST_MODEL(model_)), fresh.data());
  if (had && !inList())
    gtk_widget_grab_focus(view_);
  GtkBitset *chosen = gtk_bitset_new_empty(), *every = gtk_bitset_new_range(0, count);
  for (int64_t i = 0; i < selected; ++i)
    gtk_bitset_add(chosen, guint(picked[size_t(i)]));
  gtk_selection_model_set_selection(selection_, chosen, every);
  gtk_bitset_unref(chosen);
  gtk_bitset_unref(every);
  focusOn(focusedRow);
  gtk_editable_set_text(GTK_EDITABLE(folder_), words(ZPF_SCRATCH_TEXT_FOLDER).c_str());
  gtk_widget_set_sensitive(parentButton_, !relative.empty());
  return true;
}

void ZpfGtkTempFiles::focusOn(int64_t row) {
  if (row >= 0 && guint(row) < rows())
    gtk_column_view_scroll_to(view(), guint(row), nullptr, GTK_LIST_SCROLL_FOCUS, nullptr);
  focused_ = row >= 0 && guint(row) < rows() ? row : -1;
}

void ZpfGtkTempFiles::focusMoved(GObject *window, GParamSpec *, gpointer data) {
  zpfBarrier([&] {
    auto &self = *static_cast<ZpfGtkTempFiles *>(data);
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(window));
    if (!focus || !gtk_widget_is_ancestor(focus, self.view_))
      return;
    if (GtkWidget *label = labelUnder(focus))
      if (const guint row = gtk_column_view_cell_get_position(cellOf(label));
          row != GTK_INVALID_LIST_POSITION)
        self.focused_ = row;
  });
}

std::vector<int64_t> ZpfGtkTempFiles::selectedRows() const {
  std::vector<int64_t> out;
  GtkBitset *set = gtk_selection_model_get_selection(selection_);
  GtkBitsetIter iter;
  guint row = 0;
  for (bool more = gtk_bitset_iter_init_first(&iter, set, &row); more;
       more = gtk_bitset_iter_next(&iter, &row))
    if (row < rows())
      out.push_back(row);
  gtk_bitset_unref(set);
  return out;
}

// The rows selected, ".." left out, in the list's order.
std::vector<int64_t> ZpfGtkTempFiles::operated() const {
  std::vector<int64_t> out;
  for (const int64_t row : selectedRows())
    if (!(zpf_scratch_list_row(list_, row) & ZPF_SCRATCH_ROW_PARENT))
      out.push_back(row);
  return out;
}

// As upstream's: a click on the same column turns the order round; the
// folder is read again.
void ZpfGtkTempFiles::sort(int64_t column) {
  descending_ = zpf_scratch_list_sort_next(column_, descending_ ? 1 : 0, column) != 0;
  column_ = column;
  showSort();
  refresh();
}

void ZpfGtkTempFiles::showSort() {
  sorting_ = true;
  gtk_column_view_sort_by_column(view(), columns_[size_t(column_)],
                                 descending_ ? GTK_SORT_DESCENDING : GTK_SORT_ASCENDING);
  sorting_ = false;
}

void ZpfGtkTempFiles::refresh() {
  std::vector<std::string> names;
  for (const int64_t row : selectedRows())
    names.push_back(rowName(guint(row)));
  reload(relative(), names, list_ && focused_ >= 0 ? rowName(guint(focused_)) : std::string());
}

void ZpfGtkTempFiles::goUp() {
  if (!list_ || relative().empty())
    return;
  const std::string left = words(ZPF_SCRATCH_TEXT_LEFT);
  reload(words(ZPF_SCRATCH_TEXT_PARENT), {left}, left);
}

// Enter, a double click, or with Single-click one click, on one row.
void ZpfGtkTempFiles::openSelected(GdkModifierType modifiers) {
  const auto selected = selectedRows();
  if (!list_ || selected.size() != 1)
    return;
  const int64_t row = selected[0], kind = zpf_scratch_list_row(list_, row);
  if (kind & ZPF_SCRATCH_ROW_PARENT)
    return goUp();
  if (modifiers & GDK_ALT_MASK)
    return showProperties();
  if (kind & ZPF_SCRATCH_ROW_LINK)
    return say(words(ZPF_SCRATCH_TEXT_LINK));
  // As upstream's: Shift alone opens a folder outside.
  if ((kind & ZPF_SCRATCH_ROW_FOLDER) && (!(modifiers & GDK_SHIFT_MASK) || (modifiers & GDK_CONTROL_MASK))) {
    reload(zpfSizedString(
        [&](char *out, int64_t capacity) { return zpf_scratch_list_path(list_, row, 0, out, capacity); }));
    return;
  }
  openOutside();
}

// Delete, as upstream's: the question (No the default, as every Delete
// question here), then for mail attachments or recovery copies the second
// confirmation (Cancel the default); a protected row refuses it all before.
void ZpfGtkTempFiles::deleteSelected() {
  if (!list_)
    return;
  const auto rows = operated();
  const int64_t asked = zpf_scratch_list_check(list_, rows.data(), int64_t(rows.size()));
  if (asked < 0)
    return say(failed(asked));
  if (asked == 0)
    return;
  const auto question = [&](int64_t part) {
    return zpfCoreText(zpf_scratch_list_question, list_, rows.data(), int64_t(rows.size()), part);
  };
  // One row's question holds its Properties, whose count, sized by the
  // folder's entries, can run out of memory: said as any failure, and 7zpfm
  // goes on.
  int64_t read = ZPFM_OK;
  std::string scratch;
  const std::string body = zpfSizedString(
      [&](char *out, int64_t capacity) {
        return zpf_scratch_list_question(list_, rows.data(), int64_t(rows.size()), 1, zpfTextLookup, &scratch,
                                         out, capacity);
      },
      &read);
  if (body.empty()) {
    say(failed(read));
    return refresh();
  }
  if (zpfAsk(window(), question(0), body, {zpfTr("&Yes"), zpfTr("&No"), zpfTr("&Cancel")}, 1, 2) != 0)
    return;
  if (asked == ZPF_SCRATCH_ASK_KEPT) {
    // No words, no second confirmation: nothing is deleted.
    const std::string warning = question(2);
    if (warning.empty())
      return say(words(ZPF_SCRATCH_TEXT_FAILURE));
    if (zpfAsk(window(), words(ZPF_SCRATCH_TEXT_TITLE), warning,
               {words(ZPF_SCRATCH_TEXT_DELETE), zpfTr("&Cancel")}, 1, 1) != 0)
      return;
  }
  // As upstream's: the first failure with its path, the list as it was;
  // done, the list read again keeping the names and the focus, the first
  // row focused alone when they have gone.
  const int64_t removed =
      zpf_scratch_list_delete(list_, rows.data(), int64_t(rows.size()), zpfTextLookup, &scratch);
  if (removed != ZPFM_OK)
    return say(failed(removed));
  refresh();
}

void ZpfGtkTempFiles::showProperties() {
  const auto rows = operated();
  if (!list_ || rows.size() != 1)
    return;
  // Its count, sized by the folder's entries, can run out of memory: said
  // as any failure, and 7zpfm goes on.
  int64_t read = ZPFM_OK;
  std::string scratch;
  const std::string props = zpfSizedString(
      [&](char *out, int64_t capacity) {
        return zpf_scratch_list_properties(list_, rows[0], zpfTextLookup, &scratch, out, capacity);
      },
      &read);
  if (props.empty()) {
    // ZPF: upstream shows an empty Properties box for an item that has gone
    say(failed(read));
    return refresh();
  }
  zpfAsk(window(), zpfTr("Properties"), props, {zpfTr("OK")}, 0, 0, {}, nullptr, "tempDirProperties");
}

// A link's commands are refused, Delete aside: said, true.
bool ZpfGtkTempFiles::refusedLink(const std::vector<int64_t> &rows) {
  if (rows.size() != 1 || !(zpf_scratch_list_row(list_, rows[0]) & ZPF_SCRATCH_ROW_LINK))
    return false;
  say(words(ZPF_SCRATCH_TEXT_LINK));
  return true;
}

// The selected item, or with none the folder listed.
std::string ZpfGtkTempFiles::chosenPath(const std::vector<int64_t> &rows) const {
  if (rows.size() == 1)
    return zpfSizedString(
        [&](char *out, int64_t capacity) { return zpf_scratch_list_path(list_, rows[0], 1, out, capacity); });
  std::string folder = words(ZPF_SCRATCH_TEXT_FOLDER);
  if (!folder.empty())
    folder.pop_back();
  return folder;
}

void ZpfGtkTempFiles::openOutside() {
  const auto rows = operated();
  if (!list_ || refusedLink(rows))
    return;
  if (openOutside_)
    openOutside_(window(), chosenPath(rows));
}

// Open Outside : 7-Zip: the list closes and the panel opens the item
// (DIVERGENCES.md: 7zFM starts a new window).
void ZpfGtkTempFiles::openInPanel() {
  const auto rows = operated();
  if (!list_ || refusedLink(rows))
    return;
  chosen_ = chosenPath(rows);
  choosing_ = true;
  gtk_widget_set_visible(popover_, FALSE);
  if (modal_)
    modal_->finishWith(0);
}

// The Name cell of row as the list shows it, or NULL while it is not shown.
GtkWidget *ZpfGtkTempFiles::nameCell(int64_t row) const {
  std::vector<GtkWidget *> pending{view_};
  while (!pending.empty()) {
    GtkWidget *widget = pending.back();
    pending.pop_back();
    if (GtkColumnViewCell *cell = cellOf(widget); cell &&
                                                  int64_t(gtk_column_view_cell_get_position(cell)) == row &&
                                                  !std::strcmp(gtk_widget_get_name(widget), "cell0"))
      return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child))
      pending.push_back(child);
  }
  return nullptr;
}

// As upstream's: one row selected: Delete, then Open Outside, Open Outside
// : 7-Zip and Properties; none: those three, Properties unavailable;
// several: Delete alone. From the keyboard, on the selection as it is, and
// nothing without a focused row.
void ZpfGtkTempFiles::contextMenu(double x, double y, bool keyboard) {
  if (keyboard && focused_ < 0)
    return;
  const size_t count = operated().size();
  g_menu_remove_all(menu_);
  const auto entry = [](GMenu *section, const std::string &label, const char *action, const char *accel) {
    GMenuItem *made = g_menu_item_new(plain(label).c_str(), action);
    if (*accel)
      g_menu_item_set_attribute(made, "accel", "s", accel);
    g_menu_append_item(section, made);
    g_object_unref(made);
  };
  GMenu *sections[3] = {g_menu_new(), g_menu_new(), g_menu_new()};
  if (count >= 1)
    entry(sections[0], words(ZPF_SCRATCH_TEXT_DELETE), "list.delete", "Delete");
  if (count <= 1) {
    const std::string outside = plain(zpfTr("Open O&utside"));
    entry(sections[1], outside, "list.outside", "<Shift>Return");
    entry(sections[1], outside + " : " + "7-Zip", "list.panel", "");
    entry(sections[2], zpfTr("Properties"), "list.properties", "<Alt>Return");
  }
  g_simple_action_set_enabled(
      G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(actions_), "properties")), count == 1);
  for (GMenu *section : sections) {
    if (g_menu_model_get_n_items(G_MENU_MODEL(section)))
      g_menu_append_section(menu_, nullptr, G_MENU_MODEL(section));
    g_object_unref(section);
  }
  // Where it points: the press, or from the keyboard the focused row.
  GtkWidget *over = gtk_widget_get_parent(popover_);
  graphene_point_t at = GRAPHENE_POINT_INIT(float(x), float(y)), in{};
  GtkWidget *from = view_;
  if (keyboard) {
    graphene_rect_t bounds{};
    from = nameCell(focused_);
    at = from && gtk_widget_compute_bounds(from, from, &bounds)
             ? GRAPHENE_POINT_INIT(bounds.size.width / 2, bounds.size.height / 2)
             : GRAPHENE_POINT_INIT(0.f, 0.f);
    if (!from)
      from = view_;
  }
  if (!gtk_widget_compute_point(from, over, &at, &in))
    in = at;
  const GdkRectangle rect{int(in.x), int(in.y), 1, 1};
  gtk_popover_set_pointing_to(GTK_POPOVER(popover_), &rect);
  gtk_popover_popup(GTK_POPOVER(popover_));
}

gboolean ZpfGtkTempFiles::keyPressed(GtkEventControllerKey *, guint keyval, guint, GdkModifierType state,
                                     gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto &self = *static_cast<ZpfGtkTempFiles *>(data);
    const auto modifiers = GdkModifierType(state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_ALT_MASK));
    switch (keyval) {
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
    case GDK_KEY_ISO_Enter:
      self.openSelected(modifiers);
      return TRUE;
    case GDK_KEY_BackSpace:
      self.goUp();
      return TRUE;
    case GDK_KEY_Delete:
    case GDK_KEY_KP_Delete:
      self.deleteSelected();
      return TRUE;
    case GDK_KEY_r:
    case GDK_KEY_R:
      if (modifiers != GDK_CONTROL_MASK)
        return FALSE;
      self.refresh();
      return TRUE;
    case GDK_KEY_F3:
    case GDK_KEY_F5:
    case GDK_KEY_F6:
      if (modifiers != GDK_CONTROL_MASK)
        return FALSE;
      self.sort(keyval == GDK_KEY_F3   ? ZPF_SCRATCH_COL_NAME
                : keyval == GDK_KEY_F5 ? ZPF_SCRATCH_COL_MODIFIED
                                       : ZPF_SCRATCH_COL_SIZE);
      return TRUE;
    case GDK_KEY_Menu:
      self.contextMenu(0, 0, true);
      return TRUE;
    case GDK_KEY_F10:
      if (modifiers != GDK_SHIFT_MASK)
        return FALSE;
      self.contextMenu(0, 0, true);
      return TRUE;
    default:
      return FALSE;
    }
  });
}

void ZpfGtkTempFiles::run() {
  ZpfGtkModal modal(0);
  modal.answers(closeButton_, 0);
  modal_ = &modal;
  modal.run(window(), parent_);
  modal_ = nullptr;
  gtk_widget_set_visible(popover_, FALSE);
  if (choosing_ && inPanel_)
    inPanel_(chosen_);
}

void zpfTempFiles(GtkWindow *parent, const ZpfPanelOptions &options, ZpfGtkTempFiles::OpenOutside openOutside,
                  ZpfGtkTempFiles::InPanel inPanel) {
  ZpfGtkTempFiles list(zpfGtkScratchRoot(), options, std::move(openOutside), std::move(inPanel), parent);
  // A store that cannot be listed is said, and the list does not open
  // (DIVERGENCES.md).
  if (!list.reload({}))
    return;
  list.run();
}
