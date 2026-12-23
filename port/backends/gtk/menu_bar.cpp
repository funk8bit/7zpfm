#include "menu_bar.h"

#include "about_dialog.h"
#include "benchmark_dialog.h"
#include "compress_dialog.h"
#include "desktop_integration.h"
#include "extract_dialog.h"

#include "localisation.h"
#include "message.h"
#include "operations.h"
#include "progress_window.h"
#include "panel.h"
#include "options_dialog.h"
#include "properties_dialog.h"
#include "seams.h"
#include "temp_files.h"
#include "../../abi/display/zpfm_display.h"
#include "../../abi/display/zpfm_selection_type.h"
#include "../../abi/display/zpfm_view.h"
#include "../../abi/places/zpfm_places.h"
#include "../../abi/launch/zpfm_cli.h"
#include "../../abi/link/zpfm_link.h"
#include "../../abi/options/zpfm_options.h"
#include "../../core/os/fatal_exit.hpp"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstring>
#include <string>
#include <set>
#include <utility>

// ------------------------------------------------------------ the toolbars' icons

// Qt's toolbar artwork (port/backends/qt/toolbar_icons.h), drawn the same way
// on its 32-unit grid with GSK's paths; disabled, each colour its grey,
// translucent, as Qt's icon engine draws a disabled action.
#define ZPF_TYPE_GTK_ICON (zpf_gtk_icon_get_type())
G_DECLARE_FINAL_TYPE(ZpfGtkIcon, zpf_gtk_icon, ZPF, GTK_ICON, GObject)
struct _ZpfGtkIcon {
  GObject parent_instance;
  int action; // Add, Extract, Test, Copy, Move, Delete, Info
  bool disabled;
};
namespace {

// Whether Shift is held now, as window's keyboard says, or as the probe
// says instead (seams.h's shiftHeld).
bool shiftHeld(GtkWindow *window) {
  if (zpfGtkSeams().shiftHeld)
    return zpfGtkSeams().shiftHeld();
  GdkDevice *keyboard =
      gdk_seat_get_keyboard(gdk_display_get_default_seat(gtk_widget_get_display(GTK_WIDGET(window))));
  return keyboard && (gdk_device_get_modifier_state(keyboard) & GDK_SHIFT_MASK);
}

// A menu bar title's menu: its popover child, or NULL.
GtkWidget *barMenu(GtkWidget *title) {
  for (GtkWidget *child = gtk_widget_get_first_child(title); child;
       child = gtk_widget_get_next_sibling(child))
    if (GTK_IS_POPOVER(child))
      return child;
  return nullptr;
}

// A menu and a still pointer. GTK gives a row the keyboard whenever the
// pointer is over it: as its menu maps and takes the pointer, when the rows
// under a still pointer change, and 80 ms after each motion event
// (GtkModelButton's open_submenu), which GDK also sends with the pointer
// still; a row with a submenu opens it then too. So a row a key reached was
// lost to the row under a pointer resting where the last click left it
// (measured under Xvfb, GTK's own View menu too), where upstream's menus
// wait for the pointer to move. Here a motion event where the last one was
// goes no further (menuMotion); a menu's keyboard starts on its first row
// as it maps, and, until the pointer moves from where it was then, a row the
// keys did not reach gives it back (ZpfGtkMenuBar::focusMoved); and its rows
// with a submenu take no pointer events (can_target) from when it is made or
// closes until the pointer moves or a button or the wheel is used there,
// seen in its surface's events before GTK picks their target (surfaceEvent),
// so that event is already theirs. Its other rows still take a click made
// with the pointer still, since GTK sends a press to the widget the last
// motion was over.
// ponytail: where the pointer is is taken in the menu's own coordinates, so
// a menu that moves under a still pointer counts as the pointer moving; the
// upgrade is the pointer's place on the screen, which GDK 4 does not give.
struct MenuPointer {
  GtkWidget *menu;
  double x, y;  // where it was last seen, in the menu's coordinates
  bool resting; // not moved since the menu mapped
};
MenuPointer *menuPointer(GtkWidget *menu) {
  GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(menu));
  return surface ? static_cast<MenuPointer *>(g_object_get_data(G_OBJECT(surface), "zpf-pointer")) : nullptr;
}
bool still(const MenuPointer &pointer, double x, double y) {
  return std::fabs(x - pointer.x) < 0.5 && std::fabs(y - pointer.y) < 0.5;
}
// The rows of widget's menu with a submenu (a popover child), its submenus'
// left out, taking pointer events or not.
void submenuRows(GtkWidget *widget, bool targets) {
  for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
       child = gtk_widget_get_next_sibling(child))
    if (!GTK_IS_POPOVER(child)) {
      for (GtkWidget *inner = gtk_widget_get_first_child(child); inner;
           inner = gtk_widget_get_next_sibling(inner))
        if (GTK_IS_POPOVER(inner))
          gtk_widget_set_can_target(child, targets);
      submenuRows(child, targets);
    }
}
void setResting(GtkWidget *menu, bool resting) {
  submenuRows(menu, !resting);
  if (MenuPointer *pointer = menuPointer(menu))
    pointer->resting = resting;
}
// menu's first row the keyboard reaches, its submenus' left out, or NULL.
GtkWidget *firstRow(GtkWidget *widget) {
  for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
       child = gtk_widget_get_next_sibling(child)) {
    if (GTK_IS_POPOVER(child))
      continue;
    if (gtk_widget_get_focusable(child) && gtk_widget_is_sensitive(child) && gtk_widget_get_mapped(child) &&
        !GTK_IS_SCROLLED_WINDOW(child) && !GTK_IS_VIEWPORT(child))
      return child;
    if (GtkWidget *found = firstRow(child))
      return found;
  }
  return nullptr;
}
void menuClosed(GtkPopover *menu, gpointer) {
  zpfBarrier([&] { setResting(GTK_WIDGET(menu), true); });
}
gboolean surfaceEvent(GSignalInvocationHint *, guint, const GValue *values, gpointer) {
  return zpfBarrier([&]() -> gboolean {
    GObject *surface = G_VALUE_HOLDS_OBJECT(&values[0]) ? G_OBJECT(g_value_get_object(&values[0])) : nullptr;
    auto *pointer = surface ? static_cast<MenuPointer *>(g_object_get_data(surface, "zpf-pointer")) : nullptr;
    if (!pointer || !pointer->resting || !G_VALUE_HOLDS_POINTER(&values[1]))
      return TRUE;
    auto *event = static_cast<GdkEvent *>(g_value_get_pointer(&values[1]));
    const GdkEventType type = gdk_event_get_event_type(event);
    double x = 0, y = 0;
    if ((type == GDK_MOTION_NOTIFY && gdk_event_get_position(event, &x, &y) && !still(*pointer, x, y)) ||
        type == GDK_BUTTON_PRESS || type == GDK_SCROLL || type == GDK_TOUCH_BEGIN)
      setResting(pointer->menu, false);
    return TRUE;
  });
}
gboolean menuMotion(GtkEventControllerLegacy *motions, GdkEvent *event, gpointer) {
  return zpfBarrier([&]() -> gboolean {
    MenuPointer *pointer = menuPointer(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(motions)));
    double x = 0, y = 0;
    if (!pointer || gdk_event_get_event_type(event) != GDK_MOTION_NOTIFY ||
        !gdk_event_get_position(event, &x, &y))
      return FALSE;
    if (still(*pointer, x, y))
      return TRUE;
    pointer->x = x;
    pointer->y = y;
    return FALSE;
  });
}

struct Painter {
  GtkSnapshot *s;
  bool disabled;
  GdkRGBA colour(const char *hex) const {
    GdkRGBA c{};
    gdk_rgba_parse(&c, hex);
    if (disabled) {
      // Qt's qGray, at alpha 150.
      const float grey = (c.red * 11 + c.green * 16 + c.blue * 5) / 32;
      c = {grey, grey, grey, 150.f / 255};
    }
    return c;
  }
  void fill(GskPathBuilder *b, const char *hex) const {
    GskPath *path = gsk_path_builder_free_to_path(b);
    const GdkRGBA c = colour(hex);
    gtk_snapshot_append_fill(s, path, GSK_FILL_RULE_WINDING, &c);
    gsk_path_unref(path);
  }
  void stroke(GskPathBuilder *b, const char *hex, float width, bool round) const {
    GskPath *path = gsk_path_builder_free_to_path(b);
    GskStroke *pen = gsk_stroke_new(width);
    if (round) {
      gsk_stroke_set_line_cap(pen, GSK_LINE_CAP_ROUND);
      gsk_stroke_set_line_join(pen, GSK_LINE_JOIN_ROUND);
    }
    const GdkRGBA c = colour(hex);
    gtk_snapshot_append_stroke(s, path, pen, &c);
    gsk_stroke_free(pen);
    gsk_path_unref(path);
  }
  static GskPathBuilder *roundedPath(float x, float y, float w, float h, float r) {
    GskPathBuilder *b = gsk_path_builder_new();
    GskRoundedRect rounded;
    const graphene_rect_t bounds = GRAPHENE_RECT_INIT(x, y, w, h);
    gsk_rounded_rect_init_from_rect(&rounded, &bounds, r);
    gsk_path_builder_add_rounded_rect(b, &rounded);
    return b;
  }
  void block(const char *hex, float x, float y, float w, float h, float r = 0) const {
    fill(roundedPath(x, y, w, h, r), hex);
  }
  void circle(const char *hex, float x, float y, float d) const {
    GskPathBuilder *b = gsk_path_builder_new();
    const graphene_point_t centre = GRAPHENE_POINT_INIT(x + d / 2, y + d / 2);
    gsk_path_builder_add_circle(b, &centre, d / 2);
    fill(b, hex);
  }
  void polygon(const char *hex, std::initializer_list<std::pair<float, float>> points) const {
    GskPathBuilder *b = gsk_path_builder_new();
    bool first = true;
    for (const auto &p : points) {
      if (first)
        gsk_path_builder_move_to(b, p.first, p.second);
      else
        gsk_path_builder_line_to(b, p.first, p.second);
      first = false;
    }
    gsk_path_builder_close(b);
    fill(b, hex);
  }
  void strokeLine(const char *hex, float width, float x1, float y1, float x2, float y2) const {
    GskPathBuilder *b = gsk_path_builder_new();
    gsk_path_builder_move_to(b, x1, y1);
    gsk_path_builder_line_to(b, x2, y2);
    stroke(b, hex, width, true);
  }
  void archive() const {
    block("#d99738", 3, 8, 23, 20, 1.5);
    polygon("#f6c45b", {{3, 8}, {8, 4}, {24, 4}, {28, 8}});
    block("#e8ae45", 3, 8, 25, 5, 1);
    block("#bb7a2a", 3, 12, 25, 1);
    block("#fff0b4", 13, 4, 5, 8);
    block("#704a26", 7, 17, 8, 2, 0.6f);
  }
  void badge(bool plus) const {
    circle("#167b45", 16, 16, 15);
    circle("#2eae65", 17, 16, 14);
    if (plus) {
      strokeLine("#ffffff", 2.4f, 20, 23, 28, 23);
      strokeLine("#ffffff", 2.4f, 24, 19, 24, 27);
    } else {
      strokeLine("#ffffff", 2.4f, 20, 23, 23, 26);
      strokeLine("#ffffff", 2.4f, 23, 26, 28, 20);
    }
  }
  void page(float x, float y, const char *body, const char *edge) const {
    polygon(edge, {{x, y}, {x + 10, y}, {x + 16, y + 6}, {x + 16, y + 22}, {x, y + 22}});
    polygon(body, {{x + 1, y + 1}, {x + 9, y + 1}, {x + 15, y + 7}, {x + 15, y + 21}, {x + 1, y + 21}});
    polygon("#bce5f7", {{x + 10, y + 1}, {x + 10, y + 6}, {x + 15, y + 6}});
  }
  void draw(int action) const {
    switch (action) {
    case 0: // Add
      archive();
      badge(true);
      break;
    case 2: // Test
      archive();
      badge(false);
      break;
    case 1: // Extract: an open destination folder, a downward arrow
      block("#267fa7", 2, 13, 27, 16, 1.5);
      polygon("#51b6e3", {{2, 13}, {2, 10}, {11, 10}, {14, 13}, {29, 13}, {29, 27}, {2, 27}});
      polygon("#83d0ef", {{2, 18}, {29, 18}, {26, 29}, {4, 29}});
      polygon("#aa6925", {{12, 3}, {19, 3}, {19, 11}, {24, 11}, {15.5f, 20}, {7, 11}, {12, 11}});
      polygon("#f7bd4b", {{13, 3}, {18, 3}, {18, 12}, {22, 12}, {15.5f, 18.5f}, {9, 12}, {13, 12}});
      break;
    case 3: // Copy
      page(3, 2, "#d6edf7", "#5797b7");
      page(12, 9, "#f5fbff", "#3294c5");
      strokeLine("#61afd3", 1.5f, 16, 20, 24, 20);
      strokeLine("#61afd3", 1.5f, 16, 24, 24, 24);
      break;
    case 4: // Move
      page(3, 3, "#f5fbff", "#3294c5");
      strokeLine("#75b9d8", 1.5f, 7, 13, 14, 13);
      strokeLine("#75b9d8", 1.5f, 7, 17, 12, 17);
      polygon("#197caa", {{12, 20}, {23, 20}, {23, 15}, {31, 23}, {23, 31}, {23, 26}, {12, 26}});
      polygon("#3daee9", {{12, 20}, {24, 20}, {24, 17}, {30, 23}, {24, 29}, {24, 25}, {12, 25}});
      break;
    case 5: // Delete
      block("#ab3545", 8, 7, 16, 23, 2);
      polygon("#e65a68", {{6, 9}, {26, 9}, {24, 29}, {8, 29}});
      block("#b93547", 6, 9, 20, 3);
      strokeLine("#ffd2d8", 1.6f, 12, 15, 13, 25);
      strokeLine("#ffd2d8", 1.6f, 20, 15, 19, 25);
      block("#da4453", 5, 5, 22, 4, 1);
      stroke(roundedPath(12, 2, 8, 4, 1), "#da4453", 2, false);
      break;
    default: // Info
      circle("#167ba9", 2, 2, 28);
      circle("#3daee9", 3, 2, 27);
      circle("#ffffff", 14.4f, 7, 3.2f);
      block("#ffffff", 14.5f, 13, 3, 11, 0.6f);
      block("#ffffff", 12, 22, 8, 2, 0.6f);
      block("#ffffff", 12.5f, 13, 5, 2, 0.6f);
      break;
    }
  }
};
void iconSnapshot(GdkPaintable *paintable, GdkSnapshot *snapshot, double width, double height) {
  zpfBarrier([&] {
    auto *icon = ZPF_GTK_ICON(paintable);
    auto *s = GTK_SNAPSHOT(snapshot);
    const float side = float(std::min(width, height));
    gtk_snapshot_save(s);
    const graphene_point_t origin = GRAPHENE_POINT_INIT(float(width - side) / 2, float(height - side) / 2);
    gtk_snapshot_translate(s, &origin);
    gtk_snapshot_scale(s, side / 32, side / 32);
    Painter{s, icon->disabled}.draw(icon->action);
    gtk_snapshot_restore(s);
  });
}
void iconInit(GdkPaintableInterface *iface) {
  iface->snapshot = iconSnapshot;
}
} // namespace
G_DEFINE_TYPE_WITH_CODE(ZpfGtkIcon, zpf_gtk_icon, G_TYPE_OBJECT,
                        G_IMPLEMENT_INTERFACE(GDK_TYPE_PAINTABLE, iconInit))
static void zpf_gtk_icon_class_init(ZpfGtkIconClass *) {
}
static void zpf_gtk_icon_init(ZpfGtkIcon *) {
}

namespace {

enum Kind {
  PLAIN,
  CHECK,
  RADIO
};

// The rows upstream checks (MyLoadMenu.cpp OnMenuActivating): its radio rows
// (CheckRadioItem: the list modes, Sort By, the Time levels; Tree view is
// 7zpfm's fifth mode) and its check rows (CheckItemByID).
int kindOf(const std::string &symbol) {
  static const std::set<std::string> radio = {"IDM_VIEW_LARGE_ICONS", "IDM_VIEW_SMALL_ICONS", "IDM_VIEW_LIST",
                                              "IDM_VIEW_DETAILS", "ZPF_VIEW_TREE"};
  static const std::set<std::string> check = {"IDM_VIEW_TWO_PANELS",
                                              "IDM_VIEW_FLAT_VIEW",
                                              "IDM_VIEW_ARCHIVE_TOOLBAR",
                                              "IDM_VIEW_STANDARD_TOOLBAR",
                                              "IDM_VIEW_TOOLBARS_LARGE_BUTTONS",
                                              "IDM_VIEW_TOOLBARS_SHOW_BUTTONS_TEXT",
                                              "IDM_VIEW_AUTO_REFRESH",
                                              "IDM_VIEW_TIME_UTC"};
  if (radio.count(symbol))
    return RADIO;
  ZpfMenuOwnRow own{};
  for (int64_t i = 0; i < zpf_menu_own_count(); ++i)
    if (zpf_menu_own_row(i, &own) == ZPFM_OK && symbol == own.symbol &&
        (!std::strcmp(own.kind, "sort") || !std::strcmp(own.kind, "time")))
      return RADIO;
  return check.count(symbol) ? CHECK : PLAIN;
}

// The list modes' rows, in ZPF_LIST_MODE_* order.
const char *const modeRows[] = {"IDM_VIEW_LARGE_ICONS", "IDM_VIEW_SMALL_ICONS", "IDM_VIEW_LIST",
                                "IDM_VIEW_DETAILS"};

// A key as the core's table writes it ("Ctrl+PgDn", "Shift+[Grey +]", "\\"):
// its GDK key values (the first the one a menu shows; a keypad's twin, as
// Qt's shortcuts take keypad keys as the main ones) and its modifiers.
GdkModifierType modifiersNamed(std::string *text) {
  int mods = 0;
  for (bool more = true; more;) {
    more = false;
    for (const auto &named :
         {std::make_pair("Shift+", GDK_SHIFT_MASK), std::make_pair("Ctrl+", GDK_CONTROL_MASK),
          std::make_pair("Alt+", GDK_ALT_MASK)})
      if (text->size() > std::strlen(named.first) &&
          text->compare(0, std::strlen(named.first), named.first) == 0) {
        mods |= named.second;
        text->erase(0, std::strlen(named.first));
        more = true;
      }
  }
  return GdkModifierType(mods);
}
// The modifiers a row's also names ("Shift+Ctrl+Alt").
int modifiersListed(const std::string &also) {
  int mods = 0;
  for (size_t at = 0; at < also.size();) {
    const size_t end = std::min(also.find('+', at), also.size());
    const std::string name = also.substr(at, end - at);
    mods |= name == "Shift"  ? GDK_SHIFT_MASK
            : name == "Ctrl" ? GDK_CONTROL_MASK
            : name == "Alt"  ? GDK_ALT_MASK
                             : 0;
    at = end + 1;
  }
  return mods;
}
std::vector<guint> keyvalsNamed(std::string name, GdkModifierType mods) {
  name.erase(
      std::remove_if(name.begin(), name.end(), [](char c) { return c == '[' || c == ']' || c == ' '; }),
      name.end());
  static const std::map<std::string, std::vector<guint>> named = {
      {"Enter", {GDK_KEY_Return, GDK_KEY_KP_Enter, GDK_KEY_ISO_Enter}},
      {"PgDn", {GDK_KEY_Page_Down, GDK_KEY_KP_Page_Down}},
      {"PgUp", {GDK_KEY_Page_Up, GDK_KEY_KP_Page_Up}},
      {"Del", {GDK_KEY_Delete, GDK_KEY_KP_Delete}},
      {"Ins", {GDK_KEY_Insert, GDK_KEY_KP_Insert}},
      {"Backspace", {GDK_KEY_BackSpace}},
      {"Tab", {GDK_KEY_Tab}},
      {"Up", {GDK_KEY_Up, GDK_KEY_KP_Up}},
      {"Left", {GDK_KEY_Left, GDK_KEY_KP_Left}},
      {"Right", {GDK_KEY_Right, GDK_KEY_KP_Right}},
      {"Menu", {GDK_KEY_Menu}},
      {"Grey+", {GDK_KEY_KP_Add}},
      {"Grey-", {GDK_KEY_KP_Subtract}},
      {"Grey*", {GDK_KEY_KP_Multiply}},
      // The character typed, the keypad's too.
      {"/", {GDK_KEY_slash, GDK_KEY_KP_Divide}}};
  if (const auto found = named.find(name); found != named.end()) {
    auto keys = found->second;
    // Shift+Tab is GDK's ISO_Left_Tab.
    if (name == "Tab" && (mods & GDK_SHIFT_MASK))
      keys.push_back(GDK_KEY_ISO_Left_Tab);
    return keys;
  }
  if (name.size() >= 2 && name[0] == 'F' && std::all_of(name.begin() + 1, name.end(), [](char c) {
        return std::isdigit(static_cast<unsigned char>(c));
      }))
    return {guint(GDK_KEY_F1 + std::stoi(name.substr(1)) - 1)};
  if (name.size() == 1)
    return {gdk_keyval_to_lower(gdk_unicode_to_keyval(guint32(static_cast<unsigned char>(name[0]))))};
  return {};
}

// The handler's name of a bookmark's row (zpf_places_menu_row), which its
// key runs; static.
const char *placeSymbol(int64_t row, int64_t index) {
  static const char *const names[2][10] = {
      {"places-set-0", "places-set-1", "places-set-2", "places-set-3", "places-set-4", "places-set-5",
       "places-set-6", "places-set-7", "places-set-8", "places-set-9"},
      {"places-open-0", "places-open-1", "places-open-2", "places-open-3", "places-open-4", "places-open-5",
       "places-open-6", "places-open-7", "places-open-8", "places-open-9"}};
  return names[row == ZPF_PLACES_MENU_SET ? 0 : 1][index];
}

} // namespace

// What a key of the window's table runs: its row's symbol and flags.
struct ZpfGtkMenuBar::Binding {
  ZpfGtkMenuBar *bar;
  std::string symbol;
  int64_t flags;
  bool ctrlDigit, shift;
};

std::string ZpfGtkMenuBar::actionName(const std::string &symbol) {
  std::string name = symbol;
  std::replace(name.begin(), name.end(), '_', '-');
  return name;
}

std::string ZpfGtkMenuBar::mnemonic(const std::string &text) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '&' && i + 1 < text.size() && text[i + 1] == '&') {
      out += '&';
      ++i;
    } else if (text[i] == '&') {
      out += '_';
    } else if (text[i] == '_') {
      out += "__";
    } else {
      out += text[i];
    }
  }
  return out;
}

ZpfGtkMenuBar::ZpfGtkMenuBar(GtkWindow *window, const ZpfEngineLink *link, ZpfGtkPanel *panel,
                             ZpfGtkPanel *second)
    : window_(GTK_WINDOW(g_object_ref(window))), link_(link), panel_(panel), panels_{panel, second} {
  actions_ = g_simple_action_group_new();
  gtk_widget_insert_action_group(GTK_WIDGET(window), "fm", G_ACTION_GROUP(actions_));
  places_ = g_simple_action_group_new();
  gtk_widget_insert_action_group(GTK_WIDGET(window), "places", G_ACTION_GROUP(places_));
  menu_ = g_menu_new();
  build();
  // 7zFM's File menu starts with the 7-Zip entries (CreateFileMenu), composed
  // as it opens (fileMenuShowing).
  fileSevenZip_ = g_menu_new();
  if (GMenuModel *file = g_menu_model_get_item_link(G_MENU_MODEL(menu_), 0, G_MENU_LINK_SUBMENU)) {
    GMenuItem *section = g_menu_item_new_section(nullptr, G_MENU_MODEL(fileSevenZip_));
    g_menu_item_set_attribute(section, "zpf-sevenzip", "b", TRUE);
    g_menu_prepend_item(G_MENU(file), section);
    g_object_unref(section);
    g_object_unref(file);
  }
  bar_ = gtk_popover_menu_bar_new_from_model(G_MENU_MODEL(menu_));
  gtk_widget_set_name(bar_, "menuBar");
  wire();
  buildToolbars();
  buildKeys();
  // The context menu, its entries' actions on the panels.
  context_ = g_menu_new();
  contextActions_ = g_simple_action_group_new();
  gtk_widget_insert_action_group(bar_, "ctx", G_ACTION_GROUP(contextActions_));
  // Each bar item's menu is its popover child: the first item's, File's,
  // composed as it maps, before GTK places the keyboard in it (its "show"
  // comes after); each giving the keyboard back as it closes, its title
  // keeping menu mode's highlight, and it and the submenus in it watched
  // (watchMenu).
  for (GtkWidget *title = gtk_widget_get_first_child(bar_); title; title = gtk_widget_get_next_sibling(title))
    if (GtkWidget *menu = barMenu(title)) {
      if (title == gtk_widget_get_first_child(bar_)) {
        g_set_weak_pointer(&fileMenu_, menu);
        g_signal_connect(menu, "map", G_CALLBACK(fileMenuShown), this);
        g_signal_connect(menu, "closed", G_CALLBACK(fileMenuClosed), this);
      }
      g_signal_connect(menu, "closed", G_CALLBACK(barMenuClosed), this);
      g_signal_connect(title, "state-flags-changed", G_CALLBACK(titleState), this);
      watchMenu(menu);
    }
  // Every surface's events, which a still pointer's menu reads before GTK
  // (watchMenu): hooked once.
  static const gulong hook = g_signal_add_emission_hook(
      g_signal_lookup("event", G_TYPE_FROM_CLASS(g_type_class_ref(GDK_TYPE_SURFACE))), 0, surfaceEvent,
      nullptr, nullptr);
  (void)hook;
  GtkEventController *barKeys = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(barKeys, GTK_PHASE_CAPTURE);
  g_signal_connect(barKeys, "key-pressed", G_CALLBACK(barKey), this);
  gtk_widget_add_controller(bar_, barKeys);
  popover_ = gtk_popover_menu_new_from_model_full(G_MENU_MODEL(context_), GTK_POPOVER_MENU_NESTED);
  gtk_widget_set_name(popover_, "panelContextMenu");
  gtk_popover_set_has_arrow(GTK_POPOVER(popover_), FALSE);
  gtk_widget_set_halign(popover_, GTK_ALIGN_START);
  gtk_widget_set_parent(popover_, panel->widget());
  watchMenu(popover_);
  // A popover that held the keyboard focus leaves it nowhere as it closes:
  // it goes to the list the menu opened over, as Qt's menu gives it back;
  // so does the focus a bar's title took as the menu closed (focusMoved).
  g_signal_connect(popover_, "closed", G_CALLBACK(+[](GtkPopover *, gpointer bar) {
                     zpfBarrier([&] {
                       auto &self = *static_cast<ZpfGtkMenuBar *>(bar);
                       GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(self.window_));
                       if (!focus || gtk_widget_is_ancestor(focus, self.popover_) ||
                           gtk_widget_is_ancestor(focus, self.bar_))
                         gtk_widget_grab_focus(self.panel_->list());
                     });
                   }),
                   this);
  for (ZpfGtkPanel *each : panels_)
    if (each)
      wirePanel(each);
  // Drags from the panels and drops on them and on the window while the
  // engine can transfer (file_clipboard.cpp), as Qt's.
  if (link_ && (link_->caps & ZPFM_CAP_TRANSFER))
    zpfAcceptDrops(
        window_, link_, panels_[0], panels_[1], [this] { return panel_ == panels_[1] ? 1 : 0; },
        [this] { return panelsShown_ && panelsShown_(); });
  clipboard_ = GDK_CLIPBOARD(g_object_ref(gtk_widget_get_clipboard(GTK_WIDGET(window))));
  focusChanged_ =
      g_signal_connect(window, "notify::focus-widget", G_CALLBACK(+[](GObject *, GParamSpec *, gpointer bar) {
                         zpfBarrier([&] {
                           static_cast<ZpfGtkMenuBar *>(bar)->focusMoved();
                           static_cast<ZpfGtkMenuBar *>(bar)->refresh();
                         });
                       }),
                       this);
  clipboardChanged_ = g_signal_connect(clipboard_, "changed", G_CALLBACK(+[](GdkClipboard *, gpointer bar) {
                                         zpfBarrier([&] { static_cast<ZpfGtkMenuBar *>(bar)->refresh(); });
                                       }),
                                       this);
  renewTime();
  refresh();
}

ZpfGtkMenuBar::~ZpfGtkMenuBar() {
  zpfForgetDrops(window_);
  for (ZpfGtkPanel *each : panels_)
    if (each) {
      each->changed = nullptr;
      each->openRow = nullptr;
      each->contextMenu = nullptr;
      each->bookmarkKey = nullptr;
      each->historyFailed = nullptr;
      gtk_widget_insert_action_group(each->widget(), "ctx", nullptr);
    }
  if (minute_)
    g_source_remove(minute_);
  // A window destroyed has dropped its handlers and its controllers.
  if (g_signal_handler_is_connected(window_, focusChanged_))
    g_signal_handler_disconnect(window_, focusChanged_);
  if (g_signal_handler_is_connected(clipboard_, clipboardChanged_))
    g_signal_handler_disconnect(clipboard_, clipboardChanged_);
  g_object_unref(clipboard_);
  if (gtk_event_controller_get_widget(keys_))
    gtk_widget_remove_controller(gtk_event_controller_get_widget(keys_), keys_);
  g_object_unref(keys_);
  g_clear_weak_pointer(&before_);
  g_clear_weak_pointer(&keyRow_);
  g_clear_weak_pointer(&fileMenu_);
  if (keyedDone_)
    g_source_remove(keyedDone_);
  if (fileEmptying_)
    g_source_remove(fileEmptying_);
  gtk_widget_unparent(popover_);
  g_object_unref(contextActions_);
  g_object_unref(places_);
  g_object_unref(context_);
  g_object_unref(fileSevenZip_);
  if (time_)
    g_object_unref(time_);
  if (diff_)
    g_object_unref(diff_);
  g_object_unref(menu_);
  g_object_unref(actions_);
  g_object_unref(window_);
}

// GTK's menu bar says nothing before it shows (G-16): the gates are asked
// again on each change of a panel, the focus and the clipboard.
void ZpfGtkMenuBar::wirePanel(ZpfGtkPanel *panel) {
  gtk_widget_insert_action_group(panel->widget(), "ctx", G_ACTION_GROUP(contextActions_));
  panel->changed = [this] {
    refresh();
  };
  panel->openRow = [this] {
    if (!refusedByKey("IDM_OPEN") && handlers_.count("IDM_OPEN"))
      handlers_["IDM_OPEN"]();
    refresh();
  };
  panel->nameClicked = [this, panel] {
    if (handlers_.count("IDM_RENAME"))
      zpfEditName(panel, GTK_WINDOW(window_), true);
  };
  panel->contextMenu = [this](double x, double y, bool keyboard, bool shift) {
    openContextMenu(x, y, keyboard, shift);
  };
  panel->bookmarkKey = [this](int digit, bool keep) {
    bookmark(digit, keep);
  };
  // A visit Folders History could not keep is said, unless the start's box
  // has said that settings are not saved (zpf_settings_store_warning_text):
  // upstream says neither.
  panel->historyFailed = [this](const std::string &text) {
    if (!link_ || !ZPF_HAS(link_, settings_store_warning_text) ||
        zpfCoreText(ZPF_CALL(link_, settings_store_warning_text)).empty())
      placesFailure(text);
  };
}

void ZpfGtkMenuBar::setActivePanel(ZpfGtkPanel *panel) {
  if (!panel || panel == panel_)
    return;
  // The context menu goes with the panel it opens over.
  gtk_popover_popdown(GTK_POPOVER(popover_));
  g_object_ref(popover_);
  gtk_widget_unparent(popover_);
  gtk_widget_set_parent(popover_, panel->widget());
  g_object_unref(popover_);
  panel_ = panel;
  refresh();
}

void ZpfGtkMenuBar::setPanelToggle(std::function<void()> toggle, std::function<bool()> shown) {
  handlers_["IDM_VIEW_TWO_PANELS"] = std::move(toggle);
  panelsShown_ = std::move(shown);
  refresh();
}

void ZpfGtkMenuBar::setHandler(const std::string &symbol, std::function<void()> handler) {
  handlers_[symbol] = std::move(handler);
}

// ------------------------------------------------------------------ the bar

void ZpfGtkMenuBar::addAction(const std::string &symbol, int kind) {
  const std::string name = actionName(symbol);
  if (g_action_map_lookup_action(G_ACTION_MAP(actions_), name.c_str()))
    return;
  GSimpleAction *action =
      kind == CHECK ? g_simple_action_new_stateful(name.c_str(), nullptr, g_variant_new_boolean(FALSE))
      : kind == RADIO
          ? g_simple_action_new_stateful(name.c_str(), G_VARIANT_TYPE_STRING, g_variant_new_string(""))
          : g_simple_action_new(name.c_str(), nullptr);
  g_simple_action_set_enabled(action, FALSE);
  g_signal_connect(action, "activate", G_CALLBACK(activated), this);
  g_action_map_add_action(G_ACTION_MAP(actions_), G_ACTION(action));
  g_object_unref(action);
  kinds_[symbol] = kind;
}

// A row's item: its action ("fm.<name>"; a radio row's target its symbol),
// its label with its mnemonic, its key hint as GTK shows one ("accel"), and
// the row's own symbol and hint ("zpf-symbol", "zpf-hint") for the tests.
GMenuItem *ZpfGtkMenuBar::item(const std::string &symbol, const std::string &label, const char *hint) {
  const int kind = kindOf(symbol);
  addAction(symbol, kind);
  GMenuItem *made = g_menu_item_new(label.c_str(), nullptr);
  g_menu_item_set_action_and_target_value(made, ("fm." + actionName(symbol)).c_str(),
                                          kind == RADIO ? g_variant_new_string(symbol.c_str()) : nullptr);
  g_menu_item_set_attribute(made, "zpf-symbol", "s", symbol.c_str());
  g_menu_item_set_attribute(made, "zpf-hint", "s", hint ? hint : "");
  if (hint && *hint) {
    std::string text = hint;
    const GdkModifierType mods = modifiersNamed(&text);
    const auto keys = keyvalsNamed(text, mods);
    if (!keys.empty()) {
      char *accel = gtk_accelerator_name(keys[0], mods);
      g_menu_item_set_attribute(made, "accel", "s", accel);
      g_free(accel);
    }
  }
  return made;
}

// 7zpfm's own items after the row they follow (zpf_menu_own_row): Tree view's
// after Details, the file clipboard's at the end of Edit.
void ZpfGtkMenuBar::placeOwn(GMenu *section, const std::string &after) {
  ZpfMenuOwnRow own{};
  for (int64_t i = 0; i < zpf_menu_own_count(); ++i) {
    if (zpf_menu_own_row(i, &own) != ZPFM_OK || std::strcmp(own.kind, "item") || after != own.place)
      continue;
    GMenuItem *made = item(own.symbol, mnemonic(zpfTr(own.label)), own.hint);
    g_menu_append_item(section, made);
    g_object_unref(made);
    placeOwn(section, own.symbol);
  }
}

// Upstream's menu bar, as the core lays it out for every frontend: each popup
// a submenu, the rows between separators (and the Edit menu's column break)
// a section of it.
void ZpfGtkMenuBar::build() {
  struct Level {
    GMenu *menu, *section;
  };
  std::vector<Level> stack;
  GMenu *favorites = nullptr;
  for (int64_t row = 0; row < zpf_menu_layout_count(); ++row) {
    ZpfMenuRow e{};
    if (zpf_menu_layout_row(row, &e) != ZPFM_OK)
      continue;
    const std::string kind = e.kind, symbol = e.symbol;
    if (kind == "end") {
      stack.pop_back();
      continue;
    }
    if (kind == "popup") {
      GMenu *sub = symbol == "IDM_VIEW_TIME_POPUP" ? (time_ = g_menu_new()) : g_menu_new();
      GMenu *section = g_menu_new();
      g_menu_append_section(sub, nullptr, G_MENU_MODEL(section));
      // The Time submenu is titled with today's date (renewTime).
      GMenuItem *made = g_menu_item_new_submenu(mnemonic(zpfTr(e.label)).c_str(), G_MENU_MODEL(sub));
      g_menu_item_set_attribute(made, "zpf-symbol", "s", symbol.c_str());
      GMenu *into = stack.empty() ? menu_ : stack.back().section;
      if (sub == time_) {
        timeSection_ = into;
        timePlace_ = g_menu_model_get_n_items(G_MENU_MODEL(into));
        g_object_ref(time_);
      }
      g_menu_append_item(into, made);
      g_object_unref(made);
      stack.push_back({sub, section});
      // Favorites: the bookmarks' setters fill their submenu's first section.
      if (symbol == "IDM_FAVORITES")
        favorites = sub;
      else if (symbol == "IDM_ADD_TO_FAVORITES")
        setters_ = section;
      g_object_unref(section);
      g_object_unref(sub);
      continue;
    }
    if (stack.empty())
      continue;
    if (kind == "separator" || kind == "break") {
      // GTK has no column break: the Edit menu's is a section, marked so.
      GMenu *section = g_menu_new();
      GMenuItem *link = g_menu_item_new_section(nullptr, G_MENU_MODEL(section));
      if (kind == "break")
        g_menu_item_set_attribute(link, "zpf-break", "b", TRUE);
      g_menu_append_item(stack.back().menu, link);
      g_object_unref(link);
      stack.back().section = section;
      // Favorites' openers, after its separator.
      if (stack.back().menu == favorites && !openers_)
        openers_ = section;
      g_object_unref(section);
      continue;
    }
    // The Time submenu's placeholder: the core's rows take its place.
    if (symbol == "IDM_VIEW_TIME")
      continue;
    GMenuItem *made = item(symbol, mnemonic(zpfTr(e.label)), e.hint);
    if (symbol == "IDM_DIFF") {
      diff_ = made;
      diffSection_ = stack.back().section;
      diffPlace_ = g_menu_model_get_n_items(G_MENU_MODEL(diffSection_));
      continue;
    }
    g_menu_append_item(stack.back().section, made);
    g_object_unref(made);
    placeOwn(stack.back().section, symbol);
  }
  // The Time submenu's rows (zpf_menu_own_row: the levels, then UTC).
  ZpfMenuOwnRow own{};
  for (int64_t i = 0; i < zpf_menu_own_count(); ++i)
    if (zpf_menu_own_row(i, &own) == ZPFM_OK &&
        (!std::strcmp(own.kind, "time") || !std::strcmp(own.kind, "utc")))
      addAction(own.symbol, kindOf(own.symbol));
  // The toolbars' own commands.
  ZpfToolbarRow bar{};
  for (int64_t i = 0; i < zpf_toolbar_layout_count(); ++i)
    if (zpf_toolbar_layout_row(i, &bar) == ZPFM_OK)
      addAction(bar.symbol, PLAIN);
  if (setters_ && openers_)
    buildPlaces(setters_, openers_);
}

// The Time submenu as upstream fills it as the View menu opens
// (MyLoadMenu.cpp): each level shows the time now, the submenu titled with
// today's date (zpf_time_menu_text); here renewed each minute, as GTK's bar
// says nothing before it opens (G-16).
void ZpfGtkMenuBar::renewTime() {
  if (!time_ || !timeSection_)
    return;
  const int64_t utc = panel_->options().time_utc != 0 ? 1 : 0;
  const auto sample = [&](int64_t level) {
    return zpfSizedString(
        [&](char *out, int64_t capacity) { return zpf_time_menu_text(level, 0, utc, out, capacity); });
  };
  g_menu_remove_all(time_);
  // The levels and UTC, with no separator, as upstream appends them.
  GMenu *levels = g_menu_new();
  ZpfMenuOwnRow own{};
  for (int64_t i = 0; i < zpf_menu_own_count(); ++i) {
    if (zpf_menu_own_row(i, &own) != ZPFM_OK || std::strcmp(own.place, "IDM_VIEW_TIME_POPUP"))
      continue;
    const bool level = !std::strcmp(own.kind, "time");
    // A time's digits are no mnemonic; UTC is shown as it is, as Qt's (no
    // catalogue holds it).
    std::string label = level ? sample(own.id) : mnemonic(own.label);
    GMenuItem *made = item(own.symbol, label, "");
    g_menu_append_item(levels, made);
    g_object_unref(made);
  }
  g_menu_append_section(time_, nullptr, G_MENU_MODEL(levels));
  g_object_unref(levels);
  GMenuItem *title = g_menu_item_new_submenu(sample(0).c_str(), G_MENU_MODEL(time_));
  g_menu_item_set_attribute(title, "zpf-symbol", "s", "IDM_VIEW_TIME_POPUP");
  g_menu_remove(timeSection_, timePlace_);
  g_menu_insert_item(timeSection_, timePlace_, title);
  g_object_unref(title);
  // Again at the next minute's start.
  if (minute_)
    g_source_remove(minute_);
  const gint64 now = g_get_real_time() / G_USEC_PER_SEC;
  minute_ = g_timeout_add_seconds(guint(60 - now % 60), minute, this);
}

gboolean ZpfGtkMenuBar::minute(gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto *bar = static_cast<ZpfGtkMenuBar *>(data);
    bar->minute_ = 0;
    bar->renewTime();
    bar->refresh();
    return G_SOURCE_REMOVE;
  });
}

// ------------------------------------------------------------- the commands

namespace {
// Select... and Deselect...'s window, upstream's CComboDialog as
// CPanel::SelectSpec shows it: titled Select or Deselect, "Mask:" over the
// field holding mask, then OK, the default (Enter in the field), and Cancel;
// Escape and the window's close button are Cancel. Modal over parent, it
// waits in a nested loop as zpfBox does (ZpfGtkModal); the probe build may
// answer it (seams.h). Whether OK took the field's text into mask.
// ponytail: a plain field for upstream's editable combo box, whose list
// SelectSpec leaves empty.
bool askMask(GtkWindow *parent, bool select, std::string &mask) {
  GtkWidget *window = gtk_window_new();
  gtk_widget_set_name(window, "selectMask");
  zpfSetWindowTitle(GTK_WINDOW(window), select ? zpfTr("Select") : zpfTr("Deselect"));
  GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_margin_start(content, 12);
  gtk_widget_set_margin_end(content, 12);
  gtk_widget_set_margin_top(content, 12);
  gtk_widget_set_margin_bottom(content, 12);
  GtkWidget *label = gtk_label_new(zpfTr("Mask:").c_str());
  gtk_widget_set_name(label, "maskLabel");
  gtk_label_set_xalign(GTK_LABEL(label), 0);
  GtkWidget *field = gtk_entry_new();
  gtk_widget_set_name(field, "mask");
  gtk_editable_set_text(GTK_EDITABLE(field), mask.c_str());
  // Upstream's field is 240 dialog units wide, about 60 characters.
  gtk_editable_set_width_chars(GTK_EDITABLE(field), 60);
  gtk_entry_set_activates_default(GTK_ENTRY(field), TRUE);
  gtk_label_set_mnemonic_widget(GTK_LABEL(label), field); // the field's accessible label
  GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_halign(buttons, GTK_ALIGN_END);
  gtk_widget_set_margin_top(buttons, 6);
  // Qt's words for its dialogs' buttons, in upstream's order.
  GtkWidget *ok = gtk_button_new_with_label(zpfTr("OK").c_str());
  gtk_widget_set_name(ok, "ok");
  GtkWidget *cancel = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Cancel")).c_str());
  gtk_widget_set_name(cancel, "cancel");
  gtk_box_append(GTK_BOX(buttons), ok);
  gtk_box_append(GTK_BOX(buttons), cancel);
  gtk_box_append(GTK_BOX(content), label);
  gtk_box_append(GTK_BOX(content), field);
  gtk_box_append(GTK_BOX(content), buttons);
  gtk_window_set_child(GTK_WINDOW(window), content);
  gtk_window_set_default_widget(GTK_WINDOW(window), ok);
  zpfEscapeCloses(GTK_WINDOW(window));
  ZpfGtkModal modal(0);
  modal.answers(ok, 1);
  modal.answers(cancel, 0);
  gtk_widget_grab_focus(field);
  const bool taken = modal.run(GTK_WINDOW(window), parent) == 1;
  if (taken)
    mask = gtk_editable_get_text(GTK_EDITABLE(field));
  gtk_window_destroy(GTK_WINDOW(window));
  return taken;
}
} // namespace

// The commands' handlers; a command without one is present and disabled.
void ZpfGtkMenuBar::wire() {
  GtkWindow *window = window_;
  const auto said = [this](const std::string &title, const std::string &error) {
    if (!error.empty())
      say(title, error);
  };
  handlers_["IDCLOSE"] = [window] {
    gtk_window_close(window);
  };
  handlers_["IDM_FOLDERS_HISTORY"] = [this] {
    showHistory();
  };
  // Delete Temporary Files (temp_files.h), with the panel's list settings;
  // Open Outside : 7-Zip opens the item in the panel (DIVERGENCES.md), which
  // words its failure.
  handlers_["IDM_TEMP_DIR"] = [this, window] {
    zpfTempFiles(
        window, panel_->options(),
        [](GtkWindow *over, const std::string &path) { zpfOpenOutsidePath(over, path); },
        [this, window](const std::string &path) {
          std::string error;
          if (!panel_->openPath(path, ZPF_NAVIGATION_NEAREST, &error) && !error.empty())
            zpfBox(window, zpfTr("Delete Temporary Files"), error);
        });
  };
  // Test, as the toolbar runs it (Qt's zpfVerifyDialog).
  handlers_["kMenuCmdID_Toolbar_Test"] = [this, window] {
    zpfVerify(panel_, "Test", window);
  };
  // Extract and Add, as the menu and the toolbar run them (the core's
  // plans).
  handlers_["kMenuCmdID_Toolbar_Extract"] = [this] {
    // In an archive's view Copy To, as upstream's CPanel::ExtractArchives.
    if (const int64_t kind = panel_->providerKind(); (kind == ZPFM_PROVIDER_ARCHIVE_ROOT ||
                                                      kind == ZPFM_PROVIDER_ARCHIVE_INSIDE) &&
                                                     handlers_.count("IDM_COPY_TO"))
      handlers_["IDM_COPY_TO"]();
    else
      sevenZipCommand("extract", true);
  };
  handlers_["kMenuCmdID_Toolbar_Add"] = [this] {
    sevenZipCommand("add", true);
  };
  // The File menu's CRC items, by the label upstream gives each
  // (resource.rc), and their methods, from the core's one table, as Qt's.
  for (int64_t row = 0; row < zpf_menu_layout_count(); ++row) {
    ZpfMenuRow e{};
    if (zpf_menu_layout_row(row, &e) != ZPFM_OK || std::strcmp(e.kind, "item"))
      continue;
    const char *method = nullptr, *label = nullptr;
    for (int64_t i = 0; zpf_hash_method(i, &method, &label) == ZPFM_OK; ++i)
      if (!std::strcmp(e.label, label))
        handlers_[e.symbol] = [this, window, method] {
          zpfVerify(panel_, method, window);
        };
  }
  // The changes and transfers, as the core plans them (operations.h), each
  // while the engine has the capability it calls, as Qt's.
  const auto other = [this]() -> ZpfGtkPanel * {
    return panelsShown_ && panelsShown_() ? (panel_ == panels_[0] ? panels_[1] : panels_[0]) : nullptr;
  };
  if (link_ && (link_->caps & ZPFM_CAP_TRANSFER)) {
    for (const char *symbol : {"IDM_COPY_TO", "IDM_MOVE_TO", "ZPF_COPY_SAME", "ZPF_MOVE_SAME"})
      handlers_[symbol] = [this, window, other, symbol] {
        zpfTransfer(link_, panel_, other(), symbol, window);
      };
    // The file clipboard (file_clipboard.cpp), as Qt's.
    handlers_["IDM_EDIT_COPY"] = [this, window] {
      zpfClipboardCopy(panel_, false, window);
    };
    handlers_["IDM_EDIT_CUT"] = [this, window] {
      zpfClipboardCopy(panel_, true, window);
    };
    handlers_["IDM_EDIT_PASTE"] = [this] {
      zpfClipboardPaste(panel_);
    };
  }
  if (link_ && (link_->caps & ZPFM_CAP_MUTATE)) {
    // As upstream's IDM_DELETE: Shift held as it is chosen (the menu, the
    // context menu or the toolbar) deletes permanently.
    handlers_["IDM_DELETE"] = [this, window] {
      zpfDelete(panel_, shiftHeld(window), window);
    };
    handlers_["ZPF_PERMANENT_DELETE"] = [this, window] {
      zpfDelete(panel_, true, window);
    };
    handlers_["IDM_RENAME"] = [this, window] {
      zpfEditName(panel_, window, false);
    };
    for (const char *symbol : {"IDM_CREATE_FOLDER", "IDM_CREATE_FILE"})
      handlers_[symbol] = [this, window, symbol] {
        zpfMutateName(panel_, symbol, window);
      };
  }
  handlers_["IDM_COMMENT"] = [this, window] {
    zpfComment(panel_, window);
  };
  // Split and Combine (the core's plans), Properties, Benchmark, About and
  // Help, as Qt's.
  if (link_) {
    handlers_["IDM_SPLIT"] = [this, window, other] {
      zpfFileParts(panel_, other(), true, window);
    };
    handlers_["IDM_COMBINE"] = [this, window, other] {
      zpfFileParts(panel_, other(), false, window);
    };
  }
  if (link_ && (link_->caps & ZPFM_CAP_PROPERTIES))
    handlers_["IDM_PROPERTIES"] = [this, window] {
      zpfProperties(link_, panel_, window);
    };
  if (link_ && (link_->caps & ZPFM_CAP_BENCHMARK))
    handlers_["IDM_BENCHMARK"] = [this, window] {
      ZpfGtkBenchmark dialog(link_);
      dialog.run(window);
    };
  handlers_["IDM_ABOUT"] = [window] {
    zpfShowAbout(window);
  };
  handlers_["IDM_HELP_CONTENTS"] = [window] {
    zpfShowHelp(window, ZPF_HELP_CONTENTS);
  };
  if (zpf_link_caps())
    handlers_["IDM_LINK"] = [this, window, other] {
      zpfLink(panel_, other(), window);
    };
  // Open and the other programs, as the core's open plan says (launch.cpp),
  // while the engine can hand items over, as Qt's wireFileMenu.
  if (link_ && (link_->caps & ZPFM_CAP_LAUNCH) && ZPF_HAS(link_, launch_command)) {
    for (const auto &[symbol, mode] :
         std::vector<std::pair<const char *, int64_t>>{{"IDM_OPEN", ZPFM_OPEN_DEFAULT},
                                                       {"IDM_OPEN_INSIDE", ZPFM_OPEN_INSIDE},
                                                       {"IDM_OPEN_OUTSIDE", ZPFM_OPEN_OUTSIDE},
                                                       {"IDM_FILE_VIEW", ZPFM_OPEN_VIEW},
                                                       {"IDM_FILE_EDIT", ZPFM_OPEN_EDIT}})
      handlers_[symbol] = [this, window, mode = mode] {
        zpfLaunchSelection(link_, panel_, mode, window);
      };
    for (const auto &[symbol, format] : std::vector<std::pair<const char *, const char *>>{
             {"IDM_OPEN_INSIDE_ONE", "*"}, {"IDM_OPEN_INSIDE_PARSER", "#"}})
      handlers_[symbol] = [this, window, format = format] {
        // A focused folder is entered, as Open Inside enters it; a focus, or
        // one that cannot be told from a file, that cannot be read opens
        // nothing, said, as Qt's.
        int64_t read = ZPFM_OK;
        const int64_t row = panel_->focusRow(&read), item = row >= 0 ? panel_->itemAt(guint(row)) : -1;
        const bool folder = item >= 0 && panel_->itemIsFolder(item, &read);
        if (read != ZPFM_OK)
          say(zpfTr("Open failed"), zpfEngineError(read));
        else if (folder)
          zpfLaunchSelection(link_, panel_, ZPFM_OPEN_INSIDE, window);
        else
          zpfOpenInsideAs(panel_, format, window);
      };
    handlers_["IDM_DIFF"] = [this, window, other] {
      zpfDiffSelection(link_, panel_, other(), window);
    };
  }
  handlers_["IDM_OPEN_PARENT_FOLDER"] = [this, said] {
    std::string error;
    if (!panel_->up(&error))
      said("7zpfm", error);
  };
  // Upstream's root is its drives folder (OpenDrivesFolder); here Volumes.
  handlers_["IDM_OPEN_ROOT_FOLDER"] = [this, said] {
    std::string error;
    if (!panel_->openPath(ZPFM_PATH_VOLUMES, ZPF_NAVIGATION_NEAREST, &error))
      said("7zpfm", error);
  };
  for (int64_t mode = 0; mode < 4; ++mode)
    handlers_[modeRows[mode]] = [this, mode] {
      panel_->setListMode(mode);
    };
  // Tree view, 7zpfm's own list mode, and its Expand All and Collapse All
  // for the focused folder (DIVERGENCES.md), as Qt's.
  handlers_["ZPF_VIEW_TREE"] = [this] {
    panel_->setListMode(ZPF_LIST_MODE_TREE);
  };
  for (const bool expand : {true, false})
    handlers_[expand ? "ZPF_TREE_EXPAND_ALL" : "ZPF_TREE_COLLAPSE_ALL"] = [this, expand] {
      panel_->treeChange(panel_->focusRow(), expand, true);
    };
  // Refresh: what cannot be listed is said in a box, the rows kept stale.
  handlers_["IDM_VIEW_REFRESH"] = [this, said] {
    std::string error;
    if (!panel_->refresh(&error))
      said(zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED), error);
  };
  // Flat View where the panel is; a Cancel in its listing's window says
  // nothing.
  handlers_["IDM_VIEW_FLAT_VIEW"] = [this, said] {
    std::string error;
    if (!panel_->setFlatView(!panel_->flatSetting(), &error))
      said(zpfTr("Flat View"), error);
  };
  ZpfMenuOwnRow own{};
  for (int64_t i = 0; i < zpf_menu_own_count(); ++i)
    if (zpf_menu_own_row(i, &own) == ZPFM_OK && !std::strcmp(own.kind, "sort"))
      handlers_[own.symbol] = [this, id = own.id] {
        panel_->sortBy(id);
      };
  // The Edit menu's selection commands, on the core's marks. A type's, as a
  // mask's, is refused in Qt's words.
  const auto selection = [this, said](std::function<int64_t(ZpfmFolder *)> apply, bool mask) {
    return [this, said, apply, mask] {
      if (!panel_->folder())
        return;
      const int64_t r = apply(panel_->folder());
      panel_->marksChanged(-1);
      if (r != ZPFM_OK)
        said(zpfTr("Selection"),
             mask ? zpfArg(zpfTr("Selection mask refused: %1"), {zpfEngineError(r)}) : zpfEngineError(r));
    };
  };
  // Select All, Deselect All and Invert Selection: in alternative selection
  // mode the marks alone (zpf_display_marks).
  const auto marks = [this, selection](int64_t op, int64_t arg) {
    return selection(
        [this, op, arg](ZpfmFolder *f) {
          return zpf_display_marks(f, op, arg, panel_->options().alternative);
        },
        false);
  };
  handlers_["IDM_SELECT_ALL"] = marks(ZPFM_SEL_OP_SELECT_ALL, ZPFM_TRUE);
  handlers_["IDM_DESELECT_ALL"] = marks(ZPFM_SEL_OP_SELECT_ALL, ZPFM_FALSE);
  handlers_["IDM_INVERT_SELECTION"] = marks(ZPFM_SEL_OP_INVERT, 0);
  for (const bool select : {true, false})
    handlers_[select ? "IDM_SELECT_BY_TYPE" : "IDM_DESELECT_BY_TYPE"] = selection(
        [this, select](ZpfmFolder *f) {
          return zpf_selection_type_apply(f, select ? 1 : 0, panel_->options().alternative);
        },
        true);
  // Select... and Deselect...: the mask asked for, "*" proposed each time as
  // upstream's SelectSpec proposes it, then the core's match over the names
  // (zpf_display_mask: in alternative selection mode the marks alone).
  for (const bool select : {true, false})
    handlers_[select ? "IDM_SELECT" : "IDM_DESELECT"] = [this, window, said, select] {
      std::string mask = "*";
      if (!askMask(window, select, mask) || !panel_->folder())
        return;
      const int64_t r =
          zpf_display_mask(panel_->folder(), mask.c_str(), select ? 1 : 0, panel_->options().alternative);
      panel_->marksChanged(-1);
      if (r != ZPFM_OK)
        said(zpfTr("Selection"), zpfArg(zpfTr("Selection mask refused: %1"), {zpfEngineError(r)}));
    };
  if (!link_ || !ZPF_HAS(link_, settings_set))
    return;
  // Options, as Qt's: every panel reads its preferences again after each
  // Apply and once the window closes, as Apply survives Cancel; one whose
  // Show ".." item changed is listed again, as upstream's RefreshAllPanels
  // (one that cannot be listed says so in its status line).
  if (ZPF_HAS(link_, settings_get))
    handlers_["IDM_OPTIONS"] = [this, window] {
      const auto reload = [this] {
        for (ZpfGtkPanel *each : panels_)
          if (each) {
            const bool dots = each->options().show_dots != 0;
            each->loadOptions();
            std::string error;
            if ((each->options().show_dots != 0) != dots && each->folder())
              each->refresh(&error);
          }
      };
      ZpfGtkOptions dialog(link_, window);
      dialog.applied = reload;
      dialog.run();
      reload();
    };
  const ZpfExtractSettingsSet set = ZPF_CALL(link_, settings_set);
  // Auto Refresh: every panel takes the choice until 7zpfm closes, saved or
  // not (zpf_refresh_setting_save); one that cannot be saved is said in the
  // status line, as the other View menu choices.
  handlers_["IDM_VIEW_AUTO_REFRESH"] = [this, set] {
    const bool on = !panel_->autoRefresh();
    const int64_t r = zpf_refresh_setting_save(set, on ? 1 : 0);
    for (ZpfGtkPanel *each : panels_)
      if (each)
        each->setAutoRefresh(on);
    if (r != ZPFM_OK)
      panel_->setWarning(zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_DISPLAY, "", r));
  };
  // The Time menu's choice applies until 7zpfm closes, saved or not, as
  // upstream keeps it (zpf_time_format_choose); one that cannot be saved is
  // said in the status line.
  const auto choose = [this, set](const char *key, int64_t value) {
    const int64_t r = zpf_time_format_choose(set, key, value);
    // Both panels show the times the new way.
    for (ZpfGtkPanel *each : panels_)
      if (each)
        each->loadOptions();
    if (r != ZPFM_OK)
      panel_->setWarning(zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_DISPLAY, key, r));
    renewTime();
  };
  for (int64_t i = 0; i < zpf_menu_own_count(); ++i) {
    if (zpf_menu_own_row(i, &own) != ZPFM_OK)
      continue;
    if (!std::strcmp(own.kind, "time"))
      handlers_[own.symbol] = [choose, level = own.id] {
        choose("FM/TimePrecision", level);
      };
    else if (!std::strcmp(own.kind, "utc"))
      handlers_[own.symbol] = [this, choose] {
        choose("FM/TimeUTC", panel_->options().time_utc ? 0 : 1);
      };
  }
  // Each Toolbars choice is made in memory and saved at once, as upstream's
  // SaveToolbarChanges: one that cannot be saved is kept until 7zpfm closes,
  // and said.
  const char *const toolbars[] = {"IDM_VIEW_ARCHIVE_TOOLBAR", "IDM_VIEW_STANDARD_TOOLBAR",
                                  "IDM_VIEW_TOOLBARS_LARGE_BUTTONS", "IDM_VIEW_TOOLBARS_SHOW_BUTTONS_TEXT"};
  for (int i = 0; i < 4; ++i)
    handlers_[toolbars[i]] = [this, set, i] {
      int64_t *field[] = {&bars_.archive, &bars_.standard, &bars_.large, &bars_.text};
      *field[i] = !*field[i];
      if (const int64_t r = zpf_toolbars_save(set, &bars_); r != ZPFM_OK)
        panel_->setWarning(
            zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_DISPLAY, "FM/Toolbars", r));
      applyToolbars();
    };
}

void ZpfGtkMenuBar::activated(GSimpleAction *action, GVariant *, gpointer bar) {
  zpfBarrier([&] {
    std::string symbol = g_action_get_name(G_ACTION(action));
    std::replace(symbol.begin(), symbol.end(), '-', '_');
    static_cast<ZpfGtkMenuBar *>(bar)->run(symbol);
  });
}

bool ZpfGtkMenuBar::enabled(const std::string &symbol) const {
  return g_action_group_get_action_enabled(G_ACTION_GROUP(actions_), actionName(symbol).c_str());
}

void ZpfGtkMenuBar::say(const std::string &title, const std::string &text) const {
  zpfBox(window_, title, text);
}

bool ZpfGtkMenuBar::run(const std::string &symbol) {
  refresh(); // the state now, whatever showed it
  if (!enabled(symbol)) {
    // Enabled as its key or the menu took it, disabled now: said as its key
    // says it.
    refusedByKey(symbol);
    return false;
  }
  const auto handler = handlers_.find(symbol);
  if (handler != handlers_.end())
    handler->second();
  refresh();
  return handler != handlers_.end();
}

bool ZpfGtkMenuBar::refusedByKey(const std::string &symbol) {
  refresh();
  if (enabled(symbol))
    return false;
  const auto refusal = refusals_.find(symbol);
  if (refusal == refusals_.end())
    return true;
  const std::string said = refusal->second.reason < 0
                               ? refusal->second.failure
                               : zpfCoreText(zpf_command_refusal_text, symbol.c_str(), refusal->second.reason,
                                             refusal->second.detail);
  if (!said.empty())
    say("7zpfm", said);
  return true;
}

void ZpfGtkMenuBar::setChecked(const std::string &symbol, bool on) {
  GAction *action = g_action_map_lookup_action(G_ACTION_MAP(actions_), actionName(symbol).c_str());
  if (action)
    g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_boolean(on));
}

void ZpfGtkMenuBar::setRadio(const std::string &symbol, bool on) {
  GAction *action = g_action_map_lookup_action(G_ACTION_MAP(actions_), actionName(symbol).c_str());
  if (action)
    g_simple_action_set_state(G_SIMPLE_ACTION(action), g_variant_new_string(on ? symbol.c_str() : ""));
}

void ZpfGtkMenuBar::refresh() {
  ++refreshes_;
  ZpfmFolder *folder = panel_->folder();
  // Diff's setting that could not be read says neither: the item and the
  // gates stay as the last read left them, and Diff says why when it runs.
  const int64_t configured = zpfDiffConfigured();
  const bool diff = configured < 0 ? diffShown_ : configured > 0;
  if (diff_ && diff != diffShown_) {
    if (diff)
      g_menu_insert_item(diffSection_, diffPlace_, diff_);
    else
      g_menu_remove(diffSection_, diffPlace_);
    diffShown_ = diff;
  }
  // Whether each command can run here, and why not, as the core decides it
  // for every frontend, asked for every action at once; only whether a
  // handler is installed and the clipboard holds files are this frontend's
  // to say. Exit, 7zpfm's own rows and the Time submenu's are this
  // frontend's alone.
  const int64_t clipboard =
      zpfClipboardFiles(gtk_widget_get_clipboard(GTK_WIDGET(window_))) ? ZPFM_CMD_CLIPBOARD_FILES : 0;
  std::vector<std::string> names;
  std::vector<const char *> symbols;
  std::vector<int64_t> flags;
  for (const auto &kind : kinds_) {
    const std::string &symbol = kind.first;
    if (symbol == "IDCLOSE" || symbol.compare(0, 4, "ZPF_") == 0 || symbol == "IDM_VIEW_TIME_UTC")
      continue;
    names.push_back(symbol);
    flags.push_back(clipboard | (diff ? ZPFM_CMD_DIFF_CONFIGURED : 0) |
                    (handlers_.count(symbol) ? ZPFM_CMD_WIRED : 0));
  }
  for (const auto &name : names)
    symbols.push_back(name.c_str());
  std::vector<int64_t> results(names.size(), ZPFM_ERR_INVALID_ARG), reasons(names.size(), 2),
      details(names.size(), 0);
  const int64_t all = names.empty()
                          ? ZPFM_OK
                          : zpf_command_gates(folder, int64_t(names.size()), symbols.data(), flags.data(),
                                              results.data(), reasons.data(), details.data());
  std::map<std::string, size_t> asked;
  for (size_t i = 0; i < names.size(); ++i)
    asked[names[i]] = i;
  for (const auto &kind : kinds_) {
    const std::string &symbol = kind.first;
    bool on = symbol == "IDCLOSE";
    if (const auto slot = asked.find(symbol); slot != asked.end()) {
      const size_t i = slot->second;
      const int64_t r = all != ZPFM_OK ? all : results[i];
      on = r == ZPFM_OK && reasons[i] == 0;
      refusals_[symbol] =
          r == ZPFM_OK ? Refusal{reasons[i], details[i], {}} : Refusal{-1, 0, zpfEngineError(r)};
    }
    if (symbol == "IDM_OPEN_PARENT_FOLDER")
      on = on && panel_->hasParent();
    if (symbol == "IDM_SELECT_BY_TYPE" || symbol == "IDM_DESELECT_BY_TYPE")
      on = on && panel_->focusRow() >= 0;
    if (symbol == "IDM_FOLDERS_HISTORY")
      on = on && panel_->placesAvailable();
    // Properties while a folder shows; About always, as Qt's.
    if (symbol == "IDM_PROPERTIES")
      on = on && panel_->folder() != nullptr;
    if (symbol == "IDM_ABOUT")
      on = true;
    // Refresh while a folder shows, Auto Refresh where it can be saved, and
    // Flat View (in Volumes too, where it sets the disk setting) but in Tree
    // view, where it does not apply, as Qt's.
    if (symbol == "IDM_VIEW_REFRESH")
      on = panel_->folder() != nullptr;
    if (symbol == "IDM_VIEW_AUTO_REFRESH")
      on = handlers_.count(symbol) != 0;
    if (symbol == "IDM_VIEW_FLAT_VIEW")
      on = panel_->folder() && panel_->listMode() != ZPF_LIST_MODE_TREE;
    // Tree view, a fifth list mode, while a folder shows, as the core gates
    // the four.
    if (symbol == "ZPF_VIEW_TREE")
      on = folder != nullptr;
    // Expand All and Collapse All: the focused folder, one that expands.
    if (symbol == "ZPF_TREE_EXPAND_ALL" || symbol == "ZPF_TREE_COLLAPSE_ALL") {
      const int64_t focus = panel_->treeShown() ? panel_->focusRow() : -1;
      on = focus >= 0 && (panel_->treeRow(guint(focus)).flags & ZPF_TREE_EXPANDABLE);
    }
    // The Time submenu's, which need only the settings' store.
    if (symbol.compare(0, 9, "ZPF_TIME_") == 0 || symbol == "IDM_VIEW_TIME_UTC")
      on = handlers_.count(symbol) != 0;
    g_simple_action_set_enabled(
        G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(actions_), actionName(symbol).c_str())), on);
  }
  // What the rows check: the list mode, the sort, the Time level and UTC,
  // the toolbars.
  for (int64_t mode = 0; mode < 4; ++mode)
    setRadio(modeRows[mode], panel_->listMode() == mode);
  setRadio("ZPF_VIEW_TREE", panel_->listMode() == ZPF_LIST_MODE_TREE);
  setChecked("IDM_VIEW_AUTO_REFRESH", panel_->autoRefresh());
  setChecked("IDM_VIEW_FLAT_VIEW", panel_->flatSetting());
  ZpfMenuOwnRow own{};
  const int64_t sorted = panel_->sortId();
  for (int64_t i = 0; i < zpf_menu_own_count(); ++i) {
    if (zpf_menu_own_row(i, &own) != ZPFM_OK)
      continue;
    if (!std::strcmp(own.kind, "sort"))
      setRadio(own.symbol, sorted == own.id);
    else if (!std::strcmp(own.kind, "time"))
      setRadio(own.symbol, own.id == panel_->options().time_precision);
  }
  setChecked("IDM_VIEW_TIME_UTC", panel_->options().time_utc != 0);
  setChecked("IDM_VIEW_TWO_PANELS", panelsShown_ && panelsShown_());
  setChecked("IDM_VIEW_ARCHIVE_TOOLBAR", bars_.archive != 0);
  setChecked("IDM_VIEW_STANDARD_TOOLBAR", bars_.standard != 0);
  setChecked("IDM_VIEW_TOOLBARS_LARGE_BUTTONS", bars_.large != 0);
  setChecked("IDM_VIEW_TOOLBARS_SHOW_BUTTONS_TEXT", bars_.text != 0);
  refreshPlaces();
}

// ------------------------------------------------------- the menus' keyboard

// The window's focus moved: where it was before the bar and the context
// menu took it kept, the title upstream's menu mode highlights let go once
// the focus leaves it, and a context menu that shows keeps the keyboard.
// GTK 4.14 on X11 gives the window the pointer's crossings out of a menu at
// the menu's own coordinates, so as the context menu opens at the pointer,
// lays itself out or closes, a bar title near the window's corner takes
// them, and the focus with them (measured under Xvfb): the focus goes back
// to the menu's first row.
void ZpfGtkMenuBar::focusMoved() {
  if (!gtk_widget_get_mapped(GTK_WIDGET(window_)))
    return;
  GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(window_));
  if (focus && gtk_widget_get_visible(popover_) && gtk_widget_is_ancestor(focus, bar_)) {
    gtk_widget_child_focus(popover_, GTK_DIR_TAB_FORWARD);
    return;
  }
  // A bar title has the keyboard in menu mode only: GTK's own, which the
  // pointer resting on a title starts, or its crossing at a menu's
  // coordinates as the menu closes under the pointer, gives it back.
  if (focus && gtk_widget_get_parent(focus) == bar_ && focus != menuItem_) {
    bool shown = false;
    for (GtkWidget *title = gtk_widget_get_first_child(bar_); title;
         title = gtk_widget_get_next_sibling(title))
      shown = shown || (barMenu(title) && gtk_widget_get_visible(barMenu(title)));
    if (!shown) {
      giveBack();
      return;
    }
  }
  // In a menu with the pointer still since it mapped, a row no key reached
  // gives the keyboard back to the row that had it.
  GtkWidget *menu = focus ? gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) : nullptr;
  if (menu && g_object_get_data(G_OBJECT(menu), "zpf-watched")) {
    const MenuPointer *pointer = menuPointer(menu);
    if (!keyed_ && pointer && pointer->resting && keyRow_ && keyRow_ != focus &&
        gtk_widget_get_mapped(keyRow_) && gtk_widget_get_ancestor(keyRow_, GTK_TYPE_POPOVER) == menu) {
      gtk_widget_grab_focus(keyRow_);
      return;
    }
    g_set_weak_pointer(&keyRow_, focus);
  }
  if (menuItem_ && focus != menuItem_) {
    GtkWidget *title = menuItem_, *titleMenu = barMenu(title);
    menuItem_ = nullptr;
    if (!titleMenu || !gtk_widget_get_visible(titleMenu))
      gtk_widget_unset_state_flags(title, GTK_STATE_FLAG_SELECTED);
  }
  if (!focus || gtk_widget_is_ancestor(focus, bar_) || gtk_widget_is_ancestor(focus, popover_))
    return;
  // A list's row stands for its list, which keeps its focused row however
  // GTK reuses the row's widget.
  for (ZpfGtkPanel *each : panels_)
    if (each && gtk_widget_is_ancestor(focus, gtk_widget_get_parent(each->list())))
      focus = each->list();
  g_set_weak_pointer(&before_, focus);
}

// The keyboard back where it was before the bar took it (the list, or its
// path box), or in the active panel's list.
void ZpfGtkMenuBar::giveBack() {
  if (!before_ || !gtk_widget_get_mapped(before_) || !gtk_widget_grab_focus(before_))
    gtk_widget_grab_focus(panel_->list());
}

// Menu mode's title keeps its highlight, which GTK's bar takes away as the
// pointer's crossing, given at a closing menu's coordinates, leaves it.
void ZpfGtkMenuBar::titleState(GtkWidget *title, GtkStateFlags, gpointer bar) {
  zpfBarrier([&] {
    if (title == static_cast<ZpfGtkMenuBar *>(bar)->menuItem_ &&
        !(gtk_widget_get_state_flags(title) & GTK_STATE_FLAG_SELECTED))
      gtk_widget_set_state_flags(title, GTK_STATE_FLAG_SELECTED, FALSE);
  });
}

// A bar menu closed: by Escape, its title highlighted with the keyboard, as
// upstream's menu mode leaves it; otherwise, a row chosen or the pointer
// elsewhere, the keyboard back where it was, as upstream's menus give it
// back. GTK leaves it on the title, unhighlighted.
void ZpfGtkMenuBar::barMenuClosed(GtkPopover *menu, gpointer bar) {
  zpfBarrier([&] {
    auto &self = *static_cast<ZpfGtkMenuBar *>(bar);
    if (!self.escaping_) {
      self.giveBack();
      return;
    }
    GtkWidget *title = gtk_widget_get_parent(GTK_WIDGET(menu));
    self.menuItem_ = title;
    gtk_widget_set_state_flags(title, GTK_STATE_FLAG_SELECTED, FALSE);
    gtk_widget_grab_focus(title);
  });
}

// A menu shown or a submenu in it (made with its rows), watched once each:
// its keyboard and a still pointer (MenuPointer), and in the bar's menus
// Escape, which it takes before GTK, whose keys stop at the menu that has
// the keyboard.
void ZpfGtkMenuBar::watchMenu(GtkWidget *widget) {
  if (GTK_IS_POPOVER(widget) && !g_object_get_data(G_OBJECT(widget), "zpf-watched")) {
    g_object_set_data(G_OBJECT(widget), "zpf-watched", widget);
    setResting(widget, true);
    g_signal_connect(widget, "map", G_CALLBACK(menuMapped), this);
    g_signal_connect(widget, "closed", G_CALLBACK(menuClosed), nullptr);
    GtkEventController *motions = gtk_event_controller_legacy_new();
    gtk_event_controller_set_propagation_phase(motions, GTK_PHASE_CAPTURE);
    g_signal_connect(motions, "event", G_CALLBACK(menuMotion), nullptr);
    gtk_widget_add_controller(widget, motions);
    GtkEventController *keys = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(menuKey), this);
    gtk_widget_add_controller(widget, keys);
  }
  for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
       child = gtk_widget_get_next_sibling(child))
    watchMenu(child);
}
// A menu mapped: the pointer's place in it kept, its rows with a submenu
// waiting for the pointer to move, its submenus watched, and its keyboard
// on its first row, as GTK places it where no row is under the pointer.
void ZpfGtkMenuBar::menuMapped(GtkWidget *menu, gpointer bar) {
  zpfBarrier([&] {
    auto &self = *static_cast<ZpfGtkMenuBar *>(bar);
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(menu));
    GdkDevice *device = gdk_seat_get_pointer(gdk_display_get_default_seat(gtk_widget_get_display(menu)));
    if (surface && device) {
      auto *pointer = g_new0(MenuPointer, 1);
      pointer->menu = menu;
      gdk_surface_get_device_position(surface, device, &pointer->x, &pointer->y, nullptr);
      g_object_set_data_full(G_OBJECT(surface), "zpf-pointer", pointer, g_free);
    }
    setResting(menu, surface && device);
    self.watchMenu(menu);
    if (GtkWidget *first = firstRow(menu)) {
      g_set_weak_pointer(&self.keyRow_, first);
      gtk_widget_grab_focus(first);
    }
  });
}
// A key in a menu: the focus it moves is the keyboard's (focusMoved), until
// the main loop goes on. Escape in a bar menu closes it as GTK's own Escape
// does (the menu that has the keyboard, and the menus it is in), into menu
// mode (barMenuClosed).
gboolean ZpfGtkMenuBar::menuKey(GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer bar) {
  return zpfBarrier([&]() -> gboolean {
    auto &self = *static_cast<ZpfGtkMenuBar *>(bar);
    self.keyed_ = true;
    if (!self.keyedDone_)
      self.keyedDone_ = g_idle_add_full(G_PRIORITY_HIGH, keyedDone, bar, nullptr);
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(self.window_));
    GtkWidget *menu = focus ? gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER) : nullptr;
    if (key != GDK_KEY_Escape || !menu || !gtk_widget_is_ancestor(menu, self.bar_))
      return FALSE;
    self.escaping_ = true;
    gtk_popover_popdown(GTK_POPOVER(menu));
    self.escaping_ = false;
    return TRUE;
  });
}
gboolean ZpfGtkMenuBar::keyedDone(gpointer bar) {
  return zpfBarrier([&]() -> gboolean {
    auto &self = *static_cast<ZpfGtkMenuBar *>(bar);
    self.keyed_ = false;
    self.keyedDone_ = 0;
    return G_SOURCE_REMOVE;
  });
}

// The bar's keys on a title, before GTK's: Escape leaves the bar
// (giveBack); in menu mode, Left and Right move the highlight to the next
// title round the bar, and Down or Return opens the title's menu, as
// upstream's do.
gboolean ZpfGtkMenuBar::barKey(GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer bar) {
  return zpfBarrier([&]() -> gboolean {
    auto &self = *static_cast<ZpfGtkMenuBar *>(bar);
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(self.window_));
    if (!focus || gtk_widget_get_parent(focus) != self.bar_)
      return FALSE;
    if (key == GDK_KEY_Escape) {
      self.menuItem_ = nullptr;
      gtk_widget_unset_state_flags(focus, GTK_STATE_FLAG_SELECTED);
      self.giveBack();
      return TRUE;
    }
    if (focus != self.menuItem_)
      return FALSE;
    const bool rtl = gtk_widget_get_direction(self.bar_) == GTK_TEXT_DIR_RTL;
    if (key == GDK_KEY_Left || key == GDK_KEY_KP_Left || key == GDK_KEY_Right || key == GDK_KEY_KP_Right) {
      const bool next = (key == GDK_KEY_Right || key == GDK_KEY_KP_Right) != rtl;
      GtkWidget *to = next ? gtk_widget_get_next_sibling(focus) : gtk_widget_get_prev_sibling(focus);
      if (!to)
        to = next ? gtk_widget_get_first_child(self.bar_) : gtk_widget_get_last_child(self.bar_);
      self.menuItem_ = to;
      gtk_widget_unset_state_flags(focus, GTK_STATE_FLAG_SELECTED);
      gtk_widget_set_state_flags(to, GTK_STATE_FLAG_SELECTED, FALSE);
      gtk_widget_grab_focus(to);
      return TRUE;
    }
    if (key == GDK_KEY_Down || key == GDK_KEY_KP_Down || key == GDK_KEY_Return || key == GDK_KEY_KP_Enter)
      return gtk_widget_activate(focus);
    return FALSE;
  });
}

// ------------------------------------------------------------------ the keys

// The focus in a panel's list, or nowhere; not in its path box.
bool ZpfGtkMenuBar::focusInList() const {
  GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(window_));
  if (!focus)
    return true;
  for (ZpfGtkPanel *each : panels_) {
    GtkWidget *scroll = each ? gtk_widget_get_parent(each->list()) : nullptr;
    if (scroll && (focus == scroll || gtk_widget_is_ancestor(focus, scroll)))
      return true;
  }
  return false;
}

gboolean ZpfGtkMenuBar::keyPressed(GtkWidget *, GVariant *, gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    const auto *binding = static_cast<const Binding *>(data);
    return binding->bar->key(binding->symbol, binding->flags, binding->ctrlDigit, binding->shift);
  });
}

bool ZpfGtkMenuBar::key(const std::string &symbol, int64_t flags, bool ctrlDigit, bool shift) {
  // Outside the list only the keys the path box passes (upstream's
  // accelerators and CMyComboBoxEdit's); the right-hand Ctrl's digits are
  // the list's (W-22).
  if (!focusInList() && !(flags & ZPF_KEY_ROW_PATH_BOX))
    return false;
  if (ctrlDigit && panel_->rightControl())
    return false;
  // The list's context menu at its focused row, Shift held as it opens.
  if (symbol == "ZPF_CONTEXT_MENU") {
    openContextMenu(0, 0, true, shift);
    return true;
  }
  // The keys whose command is another's with a twist (Copy and Move to the
  // same folder, Delete for good) take that command's gate.
  static const std::map<std::string, std::string> gated = {{"ZPF_COPY_SAME", "IDM_COPY_TO"},
                                                           {"ZPF_MOVE_SAME", "IDM_MOVE_TO"},
                                                           {"ZPF_PERMANENT_DELETE", "IDM_DELETE"}};
  const auto twin = gated.find(symbol);
  const std::string command = twin != gated.end() ? twin->second : symbol;
  if (!kinds_.count(command)) {
    // 7zpfm's own keys with no menu row (the panels', the path box's): the
    // window installs their handlers (setHandler).
    if (const auto handler = handlers_.find(symbol); handler != handlers_.end())
      handler->second();
    return true;
  }
  refresh();
  if (enabled(command) && (twin == gated.end() || handlers_.count(symbol))) {
    const auto handler = handlers_.find(symbol);
    if (handler != handlers_.end())
      handler->second();
    refresh();
    return true;
  }
  // Disabled: said in a box where the table says so (upstream's
  // CheckBeforeUpdate), and Enter's Open as its key says it.
  if ((flags & ZPF_KEY_ROW_REFUSAL) || command == "IDM_OPEN")
    refusedByKey(command);
  return true;
}

// The window's keys, the core's table in GDK's key values: each row's key,
// and the key held with each combination of the modifiers its row allows
// besides (Backspace with Shift, Ctrl or Alt), unless that is another row's
// own key, which is that row's.
void ZpfGtkMenuBar::buildKeys() {
  struct Press {
    guint keyval;
    GdkModifierType mods;
    bool operator<(const Press &o) const { return keyval != o.keyval ? keyval < o.keyval : mods < o.mods; }
  };
  std::vector<std::pair<ZpfKeyRow, std::vector<Press>>> rows;
  std::set<Press> taken;
  // The key table's rows, then the hints of 7zpfm's own menu rows (Cut,
  // Copy and Paste's Ctrl+X, Ctrl+C and Ctrl+V), as Qt's items take them.
  std::vector<ZpfKeyRow> table;
  for (int64_t i = 0; i < zpf_key_layout_count(); ++i) {
    ZpfKeyRow row{};
    if (zpf_key_layout_row(i, &row) == ZPFM_OK && *row.key)
      table.push_back(row);
  }
  for (int64_t i = 0; i < zpf_menu_own_count(); ++i) {
    ZpfMenuOwnRow own{};
    if (zpf_menu_own_row(i, &own) == ZPFM_OK && !std::strcmp(own.kind, "item") && *own.hint)
      table.push_back({own.hint, "", own.symbol, ZPF_KEY_ROW_MENU, "", ""});
  }
  // Favorites' keys (zpf_places_menu_row): Alt with a digit, Shift to keep.
  for (int64_t i = 0; i < ZPFM_BOOKMARK_COUNT; ++i)
    for (const int64_t row : {ZPF_PLACES_MENU_SET, ZPF_PLACES_MENU_OPEN}) {
      const char *hint = nullptr;
      if (zpf_places_menu_row(row, i, "", &hint, nullptr, nullptr, nullptr, 0) >= 0 && hint && *hint)
        table.push_back({hint, "", placeSymbol(row, i), ZPF_KEY_ROW_MENU, "", ""});
    }
  for (const ZpfKeyRow &row : table) {
    std::string text = row.key;
    const GdkModifierType mods = modifiersNamed(&text);
    std::vector<Press> presses;
    for (const guint keyval : keyvalsNamed(text, mods))
      presses.push_back({keyval, mods});
    for (const auto &press : presses)
      taken.insert(press);
    rows.push_back({row, presses});
  }
  keys_ = gtk_shortcut_controller_new();
  gtk_event_controller_set_name(keys_, "zpfWindowKeys");
  gtk_event_controller_set_propagation_phase(keys_, GTK_PHASE_CAPTURE);
  std::set<Press> made;
  for (const auto &entry : rows) {
    const ZpfKeyRow &row = entry.first;
    const int extra = modifiersListed(row.also);
    std::vector<Press> presses = entry.second;
    for (const auto &exact : entry.second)
      for (int some = extra; some; some = (some - 1) & extra)
        if (!taken.count({exact.keyval, GdkModifierType(exact.mods | some)}))
          presses.push_back({exact.keyval, GdkModifierType(exact.mods | some)});
    for (const auto &press : presses) {
      if (!made.insert(press).second)
        continue;
      const bool digit =
          press.keyval >= GDK_KEY_0 && press.keyval <= GDK_KEY_9 && (press.mods & GDK_CONTROL_MASK);
      auto *binding = new Binding{this, row.symbol, row.flags, digit, (press.mods & GDK_SHIFT_MASK) != 0};
      GtkShortcutAction *action = gtk_callback_action_new(keyPressed, binding, [](gpointer done) {
        zpfBarrier([&] { delete static_cast<Binding *>(done); });
      });
      GtkShortcut *shortcut = gtk_shortcut_new(gtk_keyval_trigger_new(press.keyval, press.mods), action);
      g_object_set_data_full(G_OBJECT(shortcut), "zpf-symbol", g_strdup(row.symbol), g_free);
      gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys_), shortcut);
    }
  }
  g_object_ref(keys_);
  gtk_widget_add_controller(GTK_WIDGET(window_), keys_);
}

// --------------------------------------------------------------- the toolbars

// The Archive and Standard toolbars, as the core lays them out for every
// frontend: buttons on the menu's actions, so a button is enabled exactly
// when its command is, never taking the focus (as Qt's tool buttons).
void ZpfGtkMenuBar::buildToolbars() {
  toolbars_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_name(toolbars_, "toolbars");
  archive_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_name(archive_, "archiveToolbar");
  standard_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_name(standard_, "standardToolbar");
  gtk_box_append(GTK_BOX(toolbars_), archive_);
  gtk_box_append(GTK_BOX(toolbars_), standard_);
  // FM/Toolbars in upstream's bits, read once as upstream's ReadToolbar at
  // start; one that cannot be read is the default, and said.
  if (link_ && ZPF_HAS(link_, settings_get))
    if (const int64_t r = zpf_toolbars_load(ZPF_CALL(link_, settings_get), &bars_); r != ZPFM_OK)
      if (const std::string text =
              zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_PANEL, "FM/Toolbars", r);
          !text.empty())
        panel_->setWarning(text);
  // Qt's artwork, in the buttons' order: Add, Extract, Test, Copy, Move,
  // Delete, Info.
  int icon = 0;
  for (int64_t i = 0; i < zpf_toolbar_layout_count(); ++i) {
    ZpfToolbarRow row{};
    if (zpf_toolbar_layout_row(i, &row) != ZPFM_OK)
      continue;
    const std::string words = zpfTr(row.words);
    GtkWidget *button = gtk_button_new();
    gtk_widget_set_name(button, row.symbol);
    gtk_widget_add_css_class(button, "zpf-tool");
    gtk_widget_set_focusable(button, FALSE);
    gtk_widget_set_tooltip_text(button, words.c_str());
    gtk_actionable_set_action_name(GTK_ACTIONABLE(button), ("fm." + actionName(row.symbol)).c_str());
    GtkWidget *child = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *image = gtk_image_new();
    gtk_widget_set_name(image, "icon");
    auto *normal = ZPF_GTK_ICON(g_object_new(ZPF_TYPE_GTK_ICON, nullptr));
    auto *disabled = ZPF_GTK_ICON(g_object_new(ZPF_TYPE_GTK_ICON, nullptr));
    normal->action = disabled->action = icon++;
    disabled->disabled = true;
    g_object_set_data_full(G_OBJECT(image), "zpf-normal", normal, g_object_unref);
    g_object_set_data_full(G_OBJECT(image), "zpf-disabled", disabled, g_object_unref);
    gtk_image_set_from_paintable(GTK_IMAGE(image), GDK_PAINTABLE(normal));
    // A disabled button's icon is its grey artwork, as Qt's.
    g_signal_connect(
        button, "notify::sensitive", G_CALLBACK(+[](GObject *object, GParamSpec *, gpointer image) {
          zpfBarrier([&] {
            const bool on = gtk_widget_get_sensitive(GTK_WIDGET(object));
            gtk_image_set_from_paintable(
                GTK_IMAGE(image),
                GDK_PAINTABLE(g_object_get_data(G_OBJECT(image), on ? "zpf-normal" : "zpf-disabled")));
          });
        }),
        image);
    GtkWidget *label = gtk_label_new(words.c_str());
    gtk_widget_set_name(label, "words");
    gtk_box_append(GTK_BOX(child), image);
    gtk_box_append(GTK_BOX(child), label);
    gtk_button_set_child(GTK_BUTTON(button), child);
    gtk_box_append(GTK_BOX(row.toolbar == 0 ? archive_ : standard_), button);
  }
  applyToolbars();
}

// Which toolbars show, their buttons' size (upstream's 24 or 48) and text.
void ZpfGtkMenuBar::applyToolbars() {
  gtk_widget_set_visible(archive_, bars_.archive != 0);
  gtk_widget_set_visible(standard_, bars_.standard != 0);
  for (GtkWidget *bar : {archive_, standard_})
    for (GtkWidget *button = gtk_widget_get_first_child(bar); button;
         button = gtk_widget_get_next_sibling(button)) {
      GtkWidget *child = gtk_button_get_child(GTK_BUTTON(button));
      GtkWidget *image = gtk_widget_get_first_child(child);
      gtk_image_set_pixel_size(GTK_IMAGE(image), bars_.large ? 48 : 24);
      gtk_widget_set_visible(gtk_widget_get_next_sibling(image), bars_.text != 0);
    }
  refresh();
}

// ------------------------------------------------------- the 7-Zip entries' rows

// A popover menu's row with 7zpfm's icon beside its label, where GTK's own
// rows show none beside a label (an item's "icon" makes an image GTK hides,
// on 4.14 to 4.24): a button styled as GTK's rows ("modelbutton"), put in its
// item's "custom" slot. It behaves as GtkModelButton does, by public calls:
// the pointer resting on it gives it the focus, at once or, while a submenu
// shows, after 80 ms; the focused row is highlighted ("selected") until the
// pointer leaves it or another row of its menu takes the focus; Return,
// Space, a click and its label's mnemonic choose it. One with a submenu
// opens it instead, as Right and the pointer resting on it do; Left in the
// submenu, as in GTK's own, closes the menu. Chosen, a row closes its menu
// and the menus it is in, then runs its action.
#define ZPF_TYPE_GTK_MENU_ROW (zpf_gtk_menu_row_get_type())
G_DECLARE_FINAL_TYPE(ZpfGtkMenuRow, zpf_gtk_menu_row, ZPF, GTK_MENU_ROW, GtkButton)
struct _ZpfGtkMenuRow {
  GtkButton parent_instance;
  GtkWidget *submenu; // a nested GtkPopoverMenu, or NULL
  guint opening;      // the pointer's open, pending
};
G_DEFINE_TYPE(ZpfGtkMenuRow, zpf_gtk_menu_row, GTK_TYPE_BUTTON)

namespace {

GtkWidget *menuOf(GtkWidget *widget) {
  return gtk_widget_get_ancestor(widget, GTK_TYPE_POPOVER);
}
// The focusable widgets of menu, its submenus' left out: its rows.
void menuRows(GtkWidget *widget, std::vector<GtkWidget *> &rows) {
  for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
       child = gtk_widget_get_next_sibling(child))
    if (!GTK_IS_POPOVER(child)) {
      if (gtk_widget_get_focusable(child))
        rows.push_back(child);
      menuRows(child, rows);
    }
}
// Whether a submenu of menu's shows.
bool submenuShown(GtkWidget *widget) {
  for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
       child = gtk_widget_get_next_sibling(child))
    if (GTK_IS_POPOVER(child) ? gtk_widget_get_visible(child) : submenuShown(child))
      return true;
  return false;
}
// The pointer's open (GtkModelButton's open_submenu): the row focused, its
// submenu shown and its menu's other rows' submenus hidden.
void openRow(ZpfGtkMenuRow *row) {
  row->opening = 0;
  GtkWidget *menu = menuOf(GTK_WIDGET(row));
  if (!menu)
    return;
  gtk_widget_grab_focus(GTK_WIDGET(row));
  if (row->submenu && !gtk_widget_get_visible(row->submenu)) {
    std::vector<GtkWidget *> rows;
    menuRows(menu, rows);
    for (GtkWidget *other : rows)
      if (ZPF_IS_GTK_MENU_ROW(other) && other != GTK_WIDGET(row) && ZPF_GTK_MENU_ROW(other)->submenu)
        gtk_widget_set_visible(ZPF_GTK_MENU_ROW(other)->submenu, FALSE);
    gtk_popover_popup(GTK_POPOVER(row->submenu));
  }
}
void stopOpening(ZpfGtkMenuRow *row) {
  if (row->opening)
    g_source_remove(row->opening);
  row->opening = 0;
}
gboolean opened(gpointer row) {
  return zpfBarrier([&] {
    openRow(ZPF_GTK_MENU_ROW(row));
    return G_SOURCE_REMOVE;
  });
}
void startOpening(ZpfGtkMenuRow *row) {
  stopOpening(row);
  if (!row->submenu || !gtk_widget_get_visible(row->submenu))
    row->opening = g_timeout_add(80, opened, row);
}
void rowClicked(GtkButton *button) {
  zpfBarrier([&] {
    auto *row = ZPF_GTK_MENU_ROW(button);
    if (row->submenu)
      gtk_popover_popup(GTK_POPOVER(row->submenu));
    else if (GtkWidget *menu = menuOf(GTK_WIDGET(row)))
      gtk_popover_popdown(GTK_POPOVER(menu));
  });
}
void rowAllocate(GtkWidget *widget, int width, int height, int baseline) {
  zpfBarrier([&] {
    GTK_WIDGET_CLASS(zpf_gtk_menu_row_parent_class)->size_allocate(widget, width, height, baseline);
    if (GtkWidget *submenu = ZPF_GTK_MENU_ROW(widget)->submenu)
      gtk_popover_present(GTK_POPOVER(submenu));
  });
}
void rowDispose(GObject *object) {
  zpfBarrier([&] {
    auto *row = ZPF_GTK_MENU_ROW(object);
    stopOpening(row);
    g_clear_pointer(&row->submenu, gtk_widget_unparent);
    G_OBJECT_CLASS(zpf_gtk_menu_row_parent_class)->dispose(object);
  });
}
void rowPointer(GObject *motion, GParamSpec *, gpointer data) {
  zpfBarrier([&] {
    auto *row = ZPF_GTK_MENU_ROW(data);
    GtkWidget *menu = menuOf(GTK_WIDGET(row));
    if (gtk_event_controller_motion_contains_pointer(GTK_EVENT_CONTROLLER_MOTION(motion))) {
      if (menu && submenuShown(menu))
        startOpening(row);
      else
        openRow(row);
      return;
    }
    stopOpening(row);
    if (!row->submenu || !gtk_widget_get_visible(row->submenu))
      gtk_widget_unset_state_flags(GTK_WIDGET(row), GTK_STATE_FLAG_SELECTED);
  });
}
void rowMotion(GtkEventControllerMotion *, double, double, gpointer row) {
  zpfBarrier([&] { startOpening(ZPF_GTK_MENU_ROW(row)); });
}
// Focused, the row is its menu's highlighted one.
void rowFocused(GtkEventControllerFocus *, gpointer row) {
  zpfBarrier([&] {
    std::vector<GtkWidget *> rows;
    if (GtkWidget *menu = menuOf(GTK_WIDGET(row)))
      menuRows(menu, rows);
    for (GtkWidget *other : rows)
      gtk_widget_unset_state_flags(other, GTK_STATE_FLAG_SELECTED);
    gtk_widget_set_state_flags(GTK_WIDGET(row), GTK_STATE_FLAG_SELECTED, FALSE);
  });
}
// Once the focus has moved on, to another row of its menu: that row is the
// highlighted one, GTK's own too (which its menu may already count as so).
gboolean focusMoved(gpointer data) {
  return zpfBarrier([&] {
    GtkWidget *row = GTK_WIDGET(data), *menu = menuOf(row);
    GtkRoot *root = gtk_widget_get_root(row);
    GtkWidget *now = root ? gtk_root_get_focus(root) : nullptr;
    if (now && now != row && menu && menuOf(now) == menu) {
      gtk_widget_unset_state_flags(row, GTK_STATE_FLAG_SELECTED);
      if (!ZPF_IS_GTK_MENU_ROW(now))
        gtk_widget_set_state_flags(now, GTK_STATE_FLAG_SELECTED, FALSE);
    }
    return G_SOURCE_REMOVE;
  });
}
void rowLeft(GtkEventControllerFocus *, gpointer row) {
  zpfBarrier([&] { g_idle_add_full(G_PRIORITY_HIGH_IDLE, focusMoved, g_object_ref(row), g_object_unref); });
}
// Right on a row with a submenu opens it, as GtkModelButton's focus does.
gboolean menuRowKey(GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto *row = ZPF_GTK_MENU_ROW(data);
    if (!row->submenu || (key != GDK_KEY_Right && key != GDK_KEY_KP_Right))
      return FALSE;
    gtk_popover_popup(GTK_POPOVER(row->submenu));
    return TRUE;
  });
}
// Left on a row of the submenu itself closes it and, as GTK's own submenus
// cascade, the menus it is in.
gboolean submenuKey(GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    GtkWidget *row = GTK_WIDGET(data), *submenu = ZPF_GTK_MENU_ROW(data)->submenu;
    GtkRoot *root = gtk_widget_get_root(row);
    GtkWidget *focus = root ? gtk_root_get_focus(root) : nullptr;
    if ((key != GDK_KEY_Left && key != GDK_KEY_KP_Left) || !focus || menuOf(focus) != submenu)
      return FALSE;
    gtk_popover_popdown(GTK_POPOVER(submenu));
    return TRUE;
  });
}

// A row: the icon, the label with its mnemonic ('_', a literal one doubled),
// and an action to run or a submenu (its model's rows filled by fillRows).
GtkWidget *menuRow(const char *name, const char *label, const char *action, GMenuModel *submenu) {
  auto *row = ZPF_GTK_MENU_ROW(
      g_object_new(ZPF_TYPE_GTK_MENU_ROW, "accessible-role", GTK_ACCESSIBLE_ROLE_MENU_ITEM, nullptr));
  gtk_widget_set_name(GTK_WIDGET(row), name);
  GtkWidget *content = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_box_append(GTK_BOX(content), gtk_image_new_from_resource(zpfGtkIconPath(16).c_str()));
  GtkWidget *text = gtk_label_new_with_mnemonic(label);
  gtk_label_set_xalign(GTK_LABEL(text), 0);
  gtk_widget_set_hexpand(text, TRUE);
  gtk_box_append(GTK_BOX(content), text);
  gtk_button_set_child(GTK_BUTTON(row), content);
  if (!submenu) {
    if (action)
      gtk_actionable_set_action_name(GTK_ACTIONABLE(row), action);
    return GTK_WIDGET(row);
  }
  // GtkModelButton's arrow, and its nested submenu (gtkmenusectionbox.c).
  GtkWidget *arrow = gtk_image_new_from_icon_name(
      gtk_widget_get_direction(GTK_WIDGET(row)) == GTK_TEXT_DIR_RTL ? "go-previous-symbolic"
                                                                    : "go-next-symbolic");
  gtk_widget_add_css_class(arrow, "dim-label");
  gtk_box_append(GTK_BOX(content), arrow);
  row->submenu = gtk_popover_menu_new_from_model_full(submenu, GTK_POPOVER_MENU_NESTED);
  gtk_popover_set_has_arrow(GTK_POPOVER(row->submenu), FALSE);
  gtk_widget_set_valign(row->submenu, GTK_ALIGN_START);
  gtk_popover_set_position(GTK_POPOVER(row->submenu), GTK_POS_RIGHT);
  gtk_widget_set_parent(row->submenu, GTK_WIDGET(row));
  GtkEventController *keys = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
  g_signal_connect(keys, "key-pressed", G_CALLBACK(submenuKey), row);
  gtk_widget_add_controller(row->submenu, keys);
  return GTK_WIDGET(row);
}

// Each custom item of model, its sections' too, as its row, which add puts
// in the item's slot; a row's submenu gets its rows the same way.
void fillRows(GMenuModel *model, const std::function<bool(GtkWidget *, const char *)> &add) {
  for (int i = 0; i < g_menu_model_get_n_items(model); ++i) {
    if (GMenuModel *section = g_menu_model_get_item_link(model, i, G_MENU_LINK_SECTION)) {
      fillRows(section, add);
      g_object_unref(section);
      continue;
    }
    char *slot = nullptr, *label = nullptr, *action = nullptr;
    if (!g_menu_model_get_item_attribute(model, i, "custom", "s", &slot))
      continue;
    g_menu_model_get_item_attribute(model, i, G_MENU_ATTRIBUTE_LABEL, "s", &label);
    g_menu_model_get_item_attribute(model, i, G_MENU_ATTRIBUTE_ACTION, "s", &action);
    GMenuModel *submenu = g_menu_model_get_item_link(model, i, ZPF_GTK_ROW_SUBMENU);
    GtkWidget *row = GTK_WIDGET(g_object_ref_sink(menuRow(slot, label ? label : "", action, submenu)));
    // A slot GTK did not make leaves the entry out: said on stderr (a GTK
    // whose custom rows changed), the slot named.
    if (!add(row, slot))
      g_critical("7zpfm:menu-slot-missing:%s", slot);
    else if (submenu)
      fillRows(submenu, [row](GtkWidget *child, const char *name) {
        return gtk_popover_menu_add_child(GTK_POPOVER_MENU(ZPF_GTK_MENU_ROW(row)->submenu), child, name) !=
               FALSE;
      });
    g_object_unref(row);
    if (submenu)
      g_object_unref(submenu);
    g_free(slot);
    g_free(label);
    g_free(action);
  }
}

} // namespace

static void zpf_gtk_menu_row_class_init(ZpfGtkMenuRowClass *rowClass) {
  zpfBarrier([&] {
    G_OBJECT_CLASS(rowClass)->dispose = rowDispose;
    GTK_WIDGET_CLASS(rowClass)->size_allocate = rowAllocate;
    GTK_BUTTON_CLASS(rowClass)->clicked = rowClicked;
    gtk_widget_class_set_css_name(GTK_WIDGET_CLASS(rowClass), "modelbutton");
  });
}
static void zpf_gtk_menu_row_init(ZpfGtkMenuRow *row) {
  zpfBarrier([&] {
    gtk_widget_add_css_class(GTK_WIDGET(row), "flat");
    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "notify::contains-pointer", G_CALLBACK(rowPointer), row);
    g_signal_connect(motion, "motion", G_CALLBACK(rowMotion), row);
    gtk_widget_add_controller(GTK_WIDGET(row), motion);
    GtkEventController *focus = gtk_event_controller_focus_new();
    g_signal_connect(focus, "enter", G_CALLBACK(rowFocused), row);
    g_signal_connect(focus, "leave", G_CALLBACK(rowLeft), row);
    gtk_widget_add_controller(GTK_WIDGET(row), focus);
    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(menuRowKey), row);
    gtk_widget_add_controller(GTK_WIDGET(row), keys);
  });
}

// ----------------------------------------------------------- the context menu

namespace {
// The 7-Zip submenu's command name for a core entry, as Qt's names its
// actions (sevenzip_menu.cpp, commandName); "" for a separator or a submenu.
std::string sevenZipName(const ZpfSevenZipEntry &e) {
  const std::string argument = e.argument ? e.argument : "";
  switch (e.command) {
  case ZPF_SEVENZIP_OPEN:
    return "open";
  case ZPF_SEVENZIP_OPEN_AS:
    return "open_type_" + argument;
  case ZPF_SEVENZIP_EXTRACT:
    return "extract";
  case ZPF_SEVENZIP_EXTRACT_HERE:
    return "here";
  case ZPF_SEVENZIP_EXTRACT_TO:
    return "extract_to";
  case ZPF_SEVENZIP_TEST:
    return "test";
  case ZPF_SEVENZIP_ADD:
    return "add";
  case ZPF_SEVENZIP_EMAIL:
    return "email";
  case ZPF_SEVENZIP_ADD_TO:
    return "quick_" + argument;
  case ZPF_SEVENZIP_EMAIL_TO:
    return "email_" + argument;
  case ZPF_SEVENZIP_HASH:
    return "hash_" + argument;
  case ZPF_SEVENZIP_GENERATE:
    return "generate";
  case ZPF_SEVENZIP_CHECKSUM_TEST:
    return "checksum_test";
  default:
    return {};
  }
}
// The 7-Zip page's values (zpf_context_menu_options); upstream's defaults
// for a value or a store that cannot be read, as its menu reads them. Out of
// memory, a setting's read outside any operation, ends 7zpfm at the fatal
// exit (core/os/fatal_exit.hpp).
ZpfContextMenuOptions pageOptions(const ZpfEngineLink *link) {
  ZpfContextMenuOptions page{};
  const char *failed = nullptr;
  if (zpf_context_menu_options(link && ZPF_HAS(link, settings_get) ? ZPF_CALL(link, settings_get) : nullptr,
                               &page, &failed) == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  return page;
}
} // namespace

void ZpfGtkMenuBar::contextChosen(GSimpleAction *action, GVariant *, gpointer bar) {
  zpfBarrier([&] {
    // "sevenzip-" and the entry's index.
    static_cast<ZpfGtkMenuBar *>(bar)->contextEntry(
        std::strtoll(g_action_get_name(G_ACTION(action)) + 9, nullptr, 10));
  });
}

int64_t ZpfGtkMenuBar::contextEntry(int64_t index) {
  // A source that could not be kept as the menu opened is that failure, not
  // a change.
  const int64_t r = source_                    ? zpf_context_source_check(source_.get(), panel_->folder())
                    : sourceFailed_ != ZPFM_OK ? sourceFailed_
                                               : ZPFM_ERR_CHANGED;
  if (r != ZPFM_OK) {
    say("7zpfm", r == ZPFM_ERR_CHANGED ? zpfCoreText(zpf_context_source_text) : zpfEngineError(r));
    return r;
  }
  if (index < 0 || size_t(index) >= sevenZip_.size() || sevenZip_[size_t(index)].empty())
    return ZPFM_ERR_INVALID_ARG;
  // A copy: the command's windows may open the menu again.
  const std::string command = sevenZip_[size_t(index)];
  if (const int64_t ran = sevenZipCommand(command, false, extended_); ran < 0) {
    say("7zpfm", zpfEngineError(ran));
    return ran;
  }
  return ZPFM_OK;
}

int64_t ZpfGtkMenuBar::offers(const std::string &command, bool extended) const {
  ZpfmFolder *folder = panel_->folder();
  if (!folder)
    return 0;
  const ZpfContextMenuOptions page = pageOptions(link_);
  std::string scratch;
  ZpfSevenZipMenu *menu = nullptr;
  int64_t reason = 0;
  bool found = false;
  const int64_t composed =
      zpf_sevenzip_menu(folder, page.flags,
                        (page.cascaded ? ZPF_SEVENZIP_CASCADED : 0) | (extended ? ZPF_SEVENZIP_EXTENDED : 0),
                        zpfTextLookup, &scratch, &menu, &reason);
  if (composed == ZPFM_OK)
    for (int64_t k = 0; !found && k < zpf_sevenzip_menu_count(menu); ++k) {
      ZpfSevenZipEntry e{};
      found = zpf_sevenzip_menu_entry(menu, k, &e) == ZPFM_OK && sevenZipName(e) == command;
    }
  zpf_sevenzip_menu_free(menu);
  return composed != ZPFM_OK ? composed : int64_t(found);
}

int64_t ZpfGtkMenuBar::sevenZipCommand(const std::string &command, bool toolbar, bool extended) {
  // An archive's view without the identity every operation on it is bound
  // to, or Volumes, runs nothing, as Qt's; nor does an entry the submenu
  // does not offer now (the 7-Zip page's choices may have changed since it
  // was shown), or one it could not be asked about, which is that failure.
  if (!panel_->folder() || (panel_->providerKind() != ZPFM_PROVIDER_FS && !panel_->identity()))
    return 0;
  if (const int64_t offered = toolbar ? 1 : offers(command, extended); offered <= 0)
    return offered;
  ZpfGtkPanel *other =
      panelsShown_ && panelsShown_() ? (panel_ == panels_[0] ? panels_[1] : panels_[0]) : nullptr;
  if (command == "open" || command.compare(0, 10, "open_type_") == 0) {
    // Open archive and its parsers' entries: the item opened in the panel
    // (DIVERGENCES.md), as Qt's.
    std::string error;
    if (!panel_->openAsArchive(command == "open" ? std::string() : command.substr(10), &error) &&
        !error.empty())
      say(zpfTr("Open failed"), error);
  } else if (command == "extract" || command == "here" || command == "extract_to") {
    zpfExtract(link_, panel_,
               toolbar                ? "kMenuCmdID_Toolbar_Extract"
               : command == "extract" ? "kExtract"
               : command == "here"    ? "kExtractHere"
                                      : "kExtractTo",
               window_);
  } else if (command == "test" || command.compare(0, 5, "hash_") == 0) {
    // Test and the hashes run as the File menu's and the toolbar's do: one
    // path, on the operated items alone.
    const std::string method = command == "test" ? std::string("Test") : command.substr(5);
    zpfVerify(panel_, method.c_str(), window_, ZPFM_SEL_OPERATED);
  } else if (command == "generate") {
    zpfChecksumGenerate(panel_, other, window_);
  } else if (command == "checksum_test") {
    // Testing reads the files without changing them, so nothing is listed
    // again, as Qt's.
    zpfChecksumTest(panel_, window_);
  } else if (const char *symbol = toolbar && command == "add" ? "kMenuCmdID_Toolbar_Add"
                                  : command == "add"          ? "kCompress"
                                  : command == "email"        ? "kCompressEmail"
                                  : command == "quick_7z"     ? "kCompressTo7z"
                                  : command == "quick_zip"    ? "kCompressToZip"
                                  : command == "email_7z"     ? "kCompressTo7zEmail"
                                  : command == "email_zip"    ? "kCompressToZipEmail"
                                                              : nullptr) {
    // Add's plan: the menu bar's and the toolbar's Add, the 7-Zip
    // submenu's (upstream's context menu commands).
    zpfAdd(link_, panel_, symbol, window_);
  }
  refresh();
  return 1;
}

bool zpfDesktopSelection(const std::string &action, const std::vector<std::string> &paths,
                         std::string *folder, std::vector<std::string> *names, std::string *error,
                         bool *several) {
  std::vector<const char *> list;
  for (const auto &path : paths)
    list.push_back(path.c_str());
  std::vector<int64_t> keep(list.size(), 0);
  int64_t index = -1;
  char selected[PATH_MAX + 1] = {};
  const int64_t checked = zpf_cli_desktop_selection(action.c_str(), list.data(), int64_t(list.size()),
                                                    keep.data(), &index, selected, sizeof selected);
  const bool items = checked == ZPF_CLI_SELECTION_ITEMS && several;
  if (several)
    *several = items;
  if (checked != ZPF_CLI_SELECTION_OK && !items) {
    *error = checked < 0
                 ? zpfEngineError(checked)
                 : zpfCoreText(zpf_cli_selection_text, checked, index >= 0 ? list[size_t(index)] : nullptr);
    return false;
  }
  *folder = selected;
  // Each item's name where the core found it, or its path, as the core
  // cleans it: a path is taken as it was cleaned ("/t/sub/." is sub in /t).
  names->clear();
  for (size_t k = 0; k < keep.size(); ++k)
    if (keep[k]) {
      const size_t at = size_t(keep[k] - 1), end = paths[k].find('/', at);
      int64_t r = ZPFM_OK;
      names->push_back(items ? zpfSizedString(
                                   [&](char *out, int64_t capacity) {
                                     return zpf_cli_desktop_item(list[k], out, capacity);
                                   },
                                   &r)
                             : paths[k].substr(at, end == std::string::npos ? end : end - at));
      if (r != ZPFM_OK) {
        *error = zpfEngineError(r);
        return false;
      }
    }
  return true;
}

bool ZpfGtkMenuBar::invokePaths(const std::string &command, const std::vector<std::string> &paths,
                                std::string *error) {
  std::string folder, detail;
  std::vector<std::string> names;
  bool several = false;
  if (!zpfDesktopSelection(command, paths, &folder, &names, error, &several))
    return false;
  // Items of several folders, or Add's one named twice: their paths to the
  // action, as upstream's shell extension hands them to CompressFiles (a
  // drop's, the archive in the first's folder), ExtractArchives (into the
  // first's folder) and TestArchives (named below the folder above them all).
  if (several) {
    if (command == "test") {
      for (auto &name : names)
        name.erase(0, folder == "/" ? 1 : folder.size() + 1);
      zpfVerify(panel_, "Test", window_, ZPFM_SEL_OPERATED, &names, folder.c_str());
    } else if (command == "extract" || command == "here" || command == "extract_to")
      zpfExtract(link_, panel_,
                 command == "extract" ? "kExtract"
                 : command == "here"  ? "kExtractHere"
                                      : "kExtractTo",
                 window_, &names);
    else
      zpfAddDropped(link_, window_, names, folder, {},
                    command == "add"        ? "kCompress"
                    : command == "quick_7z" ? "kCompressTo7z"
                                            : "kCompressToZip");
    return true;
  }
  int64_t opened = ZPFM_OK;
  if (!panel_->openPath(folder, ZPF_NAVIGATION_EXACT, &detail, &opened)) {
    // A listing cancelled in its window says nothing.
    if (opened == ZPFM_ERR_ABORTED)
      error->clear();
    else
      *error = zpfArg(zpfTr("Cannot open selection folder: %1"), {detail});
    return false;
  }
  // The panel selects the items the desktop named; one that has gone or
  // cannot be selected leaves the selection another, which the core refuses
  // as a context menu's entry chosen too late (zpf_context_source_check).
  std::vector<const char *> named;
  for (const auto &name : names)
    named.push_back(name.c_str());
  ZpfContextSource *made = nullptr;
  if (const int64_t r = zpf_context_source(panel_->folder(), named.data(), int64_t(named.size()), &made);
      r != ZPFM_OK) {
    *error = zpfEngineError(r);
    return false;
  }
  const std::unique_ptr<ZpfContextSource, void (*)(ZpfContextSource *)> source(made, zpf_context_source_free);
  // A row whose name cannot be read selects nothing: the command is refused
  // with that reason, not run on the rows read.
  std::map<std::string, guint> rows;
  for (guint row = 0; row < g_list_model_get_n_items(panel_->rows()); ++row)
    if (const int64_t item = panel_->itemAt(row); item >= 0) {
      std::string name;
      if (const int64_t r = panel_->itemName(item, &name); r != ZPFM_OK) {
        *error = zpfEngineError(r);
        return false;
      }
      rows.emplace(std::move(name), row);
    }
  int selected = 0;
  for (const auto &name : names)
    if (const auto row = rows.find(name); row != rows.end())
      selected += panel_->press(row->second, selected ? ZPF_KEY_CTRL : 0) == ZPFM_OK;
  if (const int64_t r = zpf_context_source_check(source.get(), panel_->folder()); r != ZPFM_OK) {
    *error = r == ZPFM_ERR_CHANGED ? zpfCoreText(zpf_context_source_text) : zpfEngineError(r);
    return false;
  }
  // Whether the submenu offers it is asked once, as the command runs.
  if (const int64_t ran = sevenZipCommand(command); ran <= 0) {
    *error = ran < 0 ? zpfEngineError(ran) : zpfTr("This operation is unavailable for the selected items.");
    return false;
  }
  return true;
}

// What a menu with the 7-Zip entries opens for, as it opens: the folder and
// its operated items, or why they could not be kept, and Shift; the last
// opening's entries dropped.
void ZpfGtkMenuBar::sevenZipOpening(bool shift) {
  if (gchar **names = g_action_group_list_actions(G_ACTION_GROUP(contextActions_))) {
    for (gchar **name = names; *name; ++name)
      g_action_map_remove_action(G_ACTION_MAP(contextActions_), *name);
    g_strfreev(names);
  }
  ZpfContextSource *made = nullptr;
  source_.reset();
  sourceFailed_ = ZPFM_OK;
  extended_ = shift;
  sevenZip_.clear();
  if (ZpfmFolder *folder = panel_->folder())
    sourceFailed_ = zpf_context_source(folder, nullptr, 0, &made);
  if (made)
    source_.reset(made, zpf_context_source_free);
}

// A 7-Zip entry: an action of its own, named by the entry's index in the
// core's menu, its item marked with its command; disabled without one (a
// menu that could not be prepared). With icons, its item is its row's slot.
void ZpfGtkMenuBar::sevenZipEntry(GMenu *into, const std::string &label, int64_t index,
                                  const std::string &command, bool icons) {
  std::string escaped;
  for (const char c : label)
    escaped += c == '_' ? "__" : std::string(1, c);
  const std::string name = "sevenzip-" + std::to_string(index);
  GSimpleAction *action = g_simple_action_new(name.c_str(), nullptr);
  g_simple_action_set_enabled(action, !command.empty());
  g_signal_connect(action, "activate", G_CALLBACK(contextChosen), this);
  g_action_map_add_action(G_ACTION_MAP(contextActions_), G_ACTION(action));
  g_object_unref(action);
  GMenuItem *menuItem = g_menu_item_new(escaped.c_str(), ("ctx." + name).c_str());
  if (!command.empty())
    g_menu_item_set_attribute(menuItem, "zpf-command", "s", command.c_str());
  if (icons)
    g_menu_item_set_attribute(menuItem, "custom", "s", name.c_str());
  g_menu_append_item(into, menuItem);
  g_object_unref(menuItem);
  if (sevenZip_.size() <= size_t(index))
    sevenZip_.resize(size_t(index) + 1);
  sevenZip_[size_t(index)] = command;
}

namespace {
// A 7-Zip submenu into menu, first or last; with icons, its item is the slot
// of its row (named name), its model the row's (ZPF_GTK_ROW_SUBMENU).
void sevenZipSubmenu(GMenu *menu, const std::string &label, GMenuModel *submenu, bool first, bool icons,
                     const std::string &name) {
  GMenuItem *made = g_menu_item_new(label.c_str(), nullptr);
  if (icons) {
    g_menu_item_set_attribute(made, "custom", "s", name.c_str());
    g_menu_item_set_link(made, ZPF_GTK_ROW_SUBMENU, submenu);
  } else {
    g_menu_item_set_submenu(made, submenu);
  }
  if (first)
    g_menu_prepend_item(menu, made);
  else
    g_menu_append_item(menu, made);
  g_object_unref(made);
}

// A popover menu refilled with 7zpfm's rows: fill changes its model, then
// each custom item's row goes in its slot (fillRows). GTK 4.14 keeps a
// removed custom item's slot name in its menu's table of slots
// (gtkmenusectionbox.c: the key is the slot's own copy, freed with the slot,
// and nothing removes it), where a later lookup of that name reads the freed
// key. So fill runs with the model taken from the menu, which drops its rows
// and its table with them; given back, the model is built into new rows and a
// new table, which only grows until the next refill: no custom item is ever
// removed from a model while a menu is built from it.
// ponytail: the menu's other rows are built again with the 7-Zip ones: the
// context menu's at each opening, as before, and the File menu's once it has
// closed with 7zpfm's rows in it (fileMenuClosed); the upgrade is a GTK whose
// menus forget a removed slot (none yet: GTK's main of 2026-12-06 still
// keeps it).
void refillMenu(GtkWidget *menu, const std::function<void()> &fill) {
  auto *popover = GTK_POPOVER_MENU(menu);
  GMenuModel *model = G_MENU_MODEL(g_object_ref(gtk_popover_menu_get_menu_model(popover)));
  gtk_popover_menu_set_menu_model(popover, nullptr);
  fill();
  gtk_popover_menu_set_menu_model(popover, model);
  fillRows(model, [popover](GtkWidget *row, const char *slot) {
    return gtk_popover_menu_add_child(popover, row, slot) != FALSE;
  });
  g_object_unref(model);
}
// Whether model, its sections included, holds a custom item: 7zpfm's row in
// a slot.
bool holdsRows(GMenuModel *model) {
  bool holds = false;
  for (int i = 0; i < g_menu_model_get_n_items(model) && !holds; ++i)
    if (GMenuModel *section = g_menu_model_get_item_link(model, i, G_MENU_LINK_SECTION)) {
      holds = holdsRows(section);
      g_object_unref(section);
    } else if (GVariant *slot =
                   g_menu_model_get_item_attribute_value(model, i, "custom", G_VARIANT_TYPE_STRING)) {
      g_variant_unref(slot);
      holds = true;
    }
  return holds;
}
} // namespace

// The 7-Zip entries as the core composes them for the operated items and
// the 7-Zip page's choices, into section: the "7-Zip" submenu and what
// follows it, or with Cascaded off every entry in a section of their own
// (newSection, which makes section that one). Entries that could not be
// prepared (their source not kept as the menu opened, sevenZipOpening, or
// the composition failing, out of memory included) are one disabled "7-Zip"
// entry, the reason in the panel's status line, where Qt's tooltip gives it:
// nothing runs without its source.
void ZpfGtkMenuBar::addSevenZip(GMenu *&section, const std::function<void()> &newSection) {
  ZpfmFolder *folder = panel_->folder();
  if (!folder)
    return;
  const ZpfContextMenuOptions page = pageOptions(link_);
  std::string scratch;
  ZpfSevenZipMenu *menu = nullptr;
  int64_t reason = 0;
  const int64_t r = sourceFailed_ != ZPFM_OK ? sourceFailed_
                                             : zpf_sevenzip_menu(folder, page.flags,
                                                                 (page.cascaded ? ZPF_SEVENZIP_CASCADED : 0) |
                                                                     (extended_ ? ZPF_SEVENZIP_EXTENDED : 0),
                                                                 zpfTextLookup, &scratch, &menu, &reason);
  const int64_t count = r == ZPFM_OK ? zpf_sevenzip_menu_count(menu) : 0;
  if (r != ZPFM_OK) {
    sevenZipEntry(section, "7-Zip", 0, std::string(), page.icons);
    panel_->setWarning(zpfEngineError(r));
  } else if (count > 0) {
    GMenu *sevenZip = page.cascaded ? g_menu_new() : nullptr;
    GMenu *inner = sevenZip ? g_menu_new() : nullptr, *submenu = nullptr, *subsection = nullptr;
    if (!sevenZip)
      newSection();
    else
      g_menu_append_section(sevenZip, nullptr, G_MENU_MODEL(inner));
    GMenu *outside = section;
    for (int64_t k = 0; k < count; ++k) {
      ZpfSevenZipEntry e{};
      if (zpf_sevenzip_menu_entry(menu, k, &e) != ZPFM_OK)
        continue;
      GMenu *holder = sevenZip && !e.outside ? inner : outside;
      if (e.level == 0 &&
          (e.command == ZPF_SEVENZIP_CRC || (e.command == ZPF_SEVENZIP_OPEN_AS && !*e.argument))) {
        if (submenu)
          g_object_unref(submenu);
        submenu = g_menu_new();
        subsection = g_menu_new();
        g_menu_append_section(submenu, nullptr, G_MENU_MODEL(subsection));
        g_object_unref(subsection);
        std::string label;
        for (const char *c = e.label; *c; ++c)
          label += *c == '_' ? "__" : std::string(1, *c);
        sevenZipSubmenu(holder, label, G_MENU_MODEL(submenu), false, page.icons,
                        "sevenzip-menu-" + std::to_string(k));
        continue;
      }
      if (e.level && !submenu)
        continue;
      if (e.command == ZPF_SEVENZIP_SEPARATOR) {
        if (e.level) {
          subsection = g_menu_new();
          g_menu_append_section(submenu, nullptr, G_MENU_MODEL(subsection));
          g_object_unref(subsection);
        }
        continue;
      }
      sevenZipEntry(e.level ? subsection : holder, e.label, k, sevenZipName(e), page.icons);
    }
    if (submenu)
      g_object_unref(submenu);
    if (sevenZip) {
      // The submenu goes before what follows it outside.
      sevenZipSubmenu(section, "7-Zip", G_MENU_MODEL(sevenZip), true, page.icons, "sevenzip-menu");
      g_object_unref(inner);
      g_object_unref(sevenZip);
    }
  }
  zpf_sevenzip_menu_free(menu);
}

void ZpfGtkMenuBar::fileMenuShown(GtkWidget *, gpointer bar) {
  zpfBarrier([&] {
    auto &self = *static_cast<ZpfGtkMenuBar *>(bar);
    self.fileMenuShowing(shiftHeld(self.window_));
  });
}

// The File menu closed: its 7-Zip rows emptied once the main loop is idle,
// with no menu built from its model (refillMenu), so that its opening only
// adds and builds no other row. Not within a loop run inside another (a
// command chosen from the menu showing its windows, its row's handler still
// running), once the menu shows again, or once it has left the bar (Exit
// destroys the window): its next opening, if any, empties them.
void ZpfGtkMenuBar::fileMenuClosed(GtkPopover *, gpointer bar) {
  zpfBarrier([&] {
    auto &self = *static_cast<ZpfGtkMenuBar *>(bar);
    if (self.fileEmptying_)
      return;
    self.fileEmptying_ = g_idle_add(
        +[](gpointer data) -> gboolean {
          return zpfBarrier([&]() -> gboolean {
            auto &self = *static_cast<ZpfGtkMenuBar *>(data);
            self.fileEmptying_ = 0;
            GtkWidget *file = self.fileMenu_;
            if (g_main_depth() == 1 && file && gtk_widget_get_parent(file) && !gtk_widget_get_visible(file) &&
                holdsRows(G_MENU_MODEL(self.fileSevenZip_)))
              refillMenu(file, [&] { g_menu_remove_all(self.fileSevenZip_); });
            return G_SOURCE_REMOVE;
          });
        },
        bar);
  });
}

// The 7-Zip section filled adding only: rows the last opening left (the
// menu opened again before they were emptied, or no closing between) are
// emptied first (refillMenu); GTK's own rows (Icons off) leave no slot name.
void ZpfGtkMenuBar::fileMenuShowing(bool shift) {
  refresh();
  sevenZipOpening(shift);
  if (holdsRows(G_MENU_MODEL(fileSevenZip_)))
    refillMenu(fileMenu_, [this] { g_menu_remove_all(fileSevenZip_); });
  g_menu_remove_all(fileSevenZip_);
  addSevenZip(fileSevenZip_, [] {});
  fillRows(G_MENU_MODEL(fileSevenZip_), [this](GtkWidget *row, const char *slot) {
    return gtk_popover_menu_bar_add_child(GTK_POPOVER_MENU_BAR(bar_), row, slot) != FALSE;
  });
}

void ZpfGtkMenuBar::openContextMenu(double x, double y, bool keyboard, bool shift) {
  // One that shows closes first. GTK 4.14's popover menu keeps a plain
  // pointer to the submenu it opened (open_submenu), which the refill below
  // destroys and only its "show" clears, for its next focus move to read. A
  // press outside the menu GDK takes to close it (check_autohide), and the
  // keys are the menu's, but a right button pressed on the list before the
  // Menu key opened it may be released there after.
  if (gtk_widget_get_visible(popover_))
    gtk_popover_popdown(GTK_POPOVER(popover_));
  refresh();
  refillMenu(popover_, [&] {
    g_menu_remove_all(context_);
    sevenZipOpening(shift);
    ZpfmFolder *folder = panel_->folder();
    GMenu *section = g_menu_new();
    g_menu_append_section(context_, nullptr, G_MENU_MODEL(section));
    const auto newSection = [&] {
      g_object_unref(section);
      section = g_menu_new();
      g_menu_append_section(context_, nullptr, G_MENU_MODEL(section));
    };
    // The File menu's rows, by their symbols, as the bar shows them.
    std::map<std::string, GMenuItem *> fileRows;
    const auto findRows = [&](GMenuModel *model, auto &&self) -> void {
      for (int i = 0; i < g_menu_model_get_n_items(model); ++i) {
        char *symbol = nullptr;
        if (g_menu_model_get_item_attribute(model, i, "zpf-symbol", "s", &symbol) && !fileRows.count(symbol))
          fileRows[symbol] = g_menu_item_new_from_model(model, i);
        g_free(symbol);
        for (const char *link : {G_MENU_LINK_SECTION, G_MENU_LINK_SUBMENU})
          if (GMenuModel *inner = g_menu_model_get_item_link(model, i, link)) {
            self(inner, self);
            g_object_unref(inner);
          }
      }
    };
    findRows(G_MENU_MODEL(menu_), findRows);
    for (int64_t i = 0; i < zpf_context_layout_count(); ++i) {
      ZpfContextRow row{};
      // Tree view's rows show in Tree view only.
      if (zpf_context_layout_row(i, &row) != ZPFM_OK || (row.tree && !panel_->treeShown()))
        continue;
      const std::string kind = row.kind;
      if (kind == "separator") {
        newSection();
      } else if (kind == "item" || kind == "popup") {
        // The CRC submenu among them, under the File menu's translated label.
        if (const auto found = fileRows.find(row.symbol); found != fileRows.end())
          g_menu_append_item(section, found->second);
      } else if (kind == "sevenzip" && folder) {
        addSevenZip(section, newSection);
      }
    }
    g_object_unref(section);
    for (auto &row : fileRows)
      g_object_unref(row.second);
  });
  // Where it points: the press, or from the keyboard the focused row.
  GtkWidget *list = panel_->list(), *scroll = gtk_widget_get_parent(list), *box = panel_->widget();
  graphene_point_t at = GRAPHENE_POINT_INIT(float(x), float(y));
  graphene_point_t in{};
  if (keyboard) {
    graphene_rect_t bounds{};
    GtkWidget *cell =
        panel_->focusRow() >= 0 ? panel_->cellWidget(guint(panel_->focusRow()), ZPF_META_Name) : nullptr;
    if (cell && gtk_widget_compute_bounds(cell, box, &bounds))
      in = GRAPHENE_POINT_INIT(bounds.origin.x + bounds.size.width / 2,
                               bounds.origin.y + bounds.size.height / 2);
  } else if (!gtk_widget_compute_point(scroll, box, &at, &in)) {
    in = at;
  }
  const GdkRectangle rect{int(in.x), int(in.y), 1, 1};
  gtk_popover_set_pointing_to(GTK_POPOVER(popover_), &rect);
  gtk_popover_popup(GTK_POPOVER(popover_));
}
